#include "VansUIInputRouter.h"
#include "../Public/VansUIScreenManager.h"
#include "../../EventCore/VansEventBus.h"
#include "../../Util/VansInputManager.h"
#include "../../Util/VansInputEvents.h"
#include <algorithm>
#include <tuple>

#include <windows.h>
#include <commctrl.h>
#include <imm.h>
#define GLFW_INCLUDE_NONE
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

namespace VansRuntime
{
    namespace
    {
        using Type=VansUIInputType;
        using KeyCode=VansUIKey;
        std::string Utf8(const wchar_t* text,int count)
        {
            int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text,count,nullptr,0,nullptr,nullptr);
            if (n<=0) return {};
            std::string result(n,0);
            WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text,count,result.data(),n,nullptr,nullptr);
            return result;
        }

        LRESULT CALLBACK InputMethod(HWND window,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data)
        {
            auto& router=*reinterpret_cast<VansUIInputRouter*>(data);
            // WM_IME_COMPOSITION 只管理未提交的组合串，最终字符统一走 GLFW 的字符事件。
            if (msg==WM_IME_COMPOSITION && (l&GCS_COMPSTR)!=0)
            {
                HIMC context=ImmGetContext(window);
                if (context)
                {
                    LONG bytes=ImmGetCompositionStringW(context,GCS_COMPSTR,nullptr,0);
                    std::wstring value;
                    if (bytes>0 && bytes<65536 && !(bytes%2))
                    {
                        value.resize(bytes/2);
                        if (ImmGetCompositionStringW(context,GCS_COMPSTR,value.data(),bytes)!=bytes) value.clear();
                    }
                    ImmReleaseContext(window,context);
                    router.Route({Type::Composition,{},KeyCode::Unknown,0,false,Utf8(value.data(),int(value.size()))});
                }
            }
            if (msg==WM_IME_ENDCOMPOSITION) router.Route({Type::Composition});
            if (msg==WM_NCDESTROY) RemoveWindowSubclass(window,InputMethod,id);
            return DefSubclassProc(window,msg,w,l);
        }

        KeyCode Translate(int key,int mods)
        {
            if (mods&GLFW_MOD_CONTROL)
            {
                switch (key)
                {
                case GLFW_KEY_A:return KeyCode::SelectAll;
                case GLFW_KEY_Z:return KeyCode::Undo;
                case GLFW_KEY_Y:return KeyCode::Redo;
                case GLFW_KEY_C:return KeyCode::Copy;
                case GLFW_KEY_X:return KeyCode::Cut;
                case GLFW_KEY_V:return KeyCode::Paste;
                }
            }
            switch (key)
            {
            case GLFW_KEY_TAB:return KeyCode::Tab;
            case GLFW_KEY_KP_ENTER:case GLFW_KEY_ENTER:return KeyCode::Enter;
            case GLFW_KEY_SPACE:return KeyCode::Space;
            case GLFW_KEY_ESCAPE:return KeyCode::Escape;
            case GLFW_KEY_LEFT:return KeyCode::Left;
            case GLFW_KEY_RIGHT:return KeyCode::Right;
            case GLFW_KEY_DOWN:return KeyCode::Down;
            case GLFW_KEY_UP:return KeyCode::Up;
            case GLFW_KEY_HOME:return KeyCode::Home;
            case GLFW_KEY_END:return KeyCode::End;
            case GLFW_KEY_DELETE:return KeyCode::DeleteKey;
            case GLFW_KEY_BACKSPACE:return KeyCode::Backspace;
            default:return KeyCode::Unknown;
            }
        }
    }

    VansUIInputRouter::VansUIInputRouter(VansUIScreenManager& screens) : m_Screens(screens)
    {
        using namespace Vans;
        auto& bus=VansEventBus::Get();
        const auto lane=VansEventLane::Input;
        m_Connections.Add(bus.Subscribe<VansKeyEvent>([this](const VansKeyEvent& e){
            Key(e.key,e.action,e.mods);
        },lane,0));
        m_Connections.Add(bus.Subscribe<VansTextInputEvent>([this](const VansTextInputEvent& e){
            if (m_Focus.expired() || e.codepoint<32 || e.codepoint>0x10ffff) return;
            auto cp=e.codepoint;
            wchar_t chars[2]={wchar_t(cp),0};
            if (cp>=0x10000)
            {
                chars[0]=wchar_t(0xd800+((cp-0x10000)>>10));
                chars[1]=wchar_t(0xdc00+(cp&1023));
            }
            Route({Type::Text,{},KeyCode::Unknown,0,false,Utf8(chars,chars[1]?2:1)});
        },lane,0));
        m_Connections.Add(bus.Subscribe<VansMouseMoveEvent>([this](const VansMouseMoveEvent& e){
            Pointer(Type::Move,e.x,e.y);
        },lane,0));
        m_Connections.Add(bus.Subscribe<VansMouseButtonEvent>([this](const VansMouseButtonEvent& e){
            if (e.button!=GLFW_MOUSE_BUTTON_LEFT || documents.empty()) return;
            double x=0,y=0;
            VansInputManager::Get().GetMousePosition(x,y);
            Pointer(e.action==GLFW_PRESS ? Type::Down : Type::Up,x,y,0,(e.mods&GLFW_MOD_SHIFT)!=0);
        },lane,0));
        m_Connections.Add(bus.Subscribe<VansMouseScrollEvent>([this](const VansMouseScrollEvent& e){
            if (documents.empty()) return;
            double x=0,y=0;
            VansInputManager::Get().GetMousePosition(x,y);
            Pointer(Type::Wheel,x,y,float(e.yOffset));
        },lane,0));
        m_Connections.Add(bus.Subscribe<VansInputFocusEvent>([this](const VansInputFocusEvent& e){
            if (!e.focused) Route({Type::Cancel});
        },lane,0));
    }

    VansUIInputRouter::~VansUIInputRouter()
    {
        m_Connections.DisconnectAll();
        Attach(nullptr);
    }

    void VansUIInputRouter::Attach(void* window)
    {
        if (window==m_Window) return;
        auto id=reinterpret_cast<UINT_PTR>(this);
        if (m_Window) RemoveWindowSubclass(static_cast<HWND>(m_Window),InputMethod,id);
        m_Window=window;
        if (window) SetWindowSubclass(static_cast<HWND>(window),InputMethod,id,id);
    }

    void VansUIInputRouter::Pointer(Type type,double x,double y,float wheel,bool shift)
    {
        if (documents.empty()) return;
        double vx,vy;
        if (viewport.TransformMouseToView(x,y,vx,vy)) Route({type,{float(vx),float(vy)},KeyCode::Unknown,wheel,shift});
        else Route({Type::Cancel});
    }

    void VansUIInputRouter::Key(int key,int action,int mods)
    {
        if (documents.empty()) return;
        VansUIInput input{action==GLFW_RELEASE ? Type::KeyUp : Type::KeyDown,{},Translate(key,mods),0,(mods&GLFW_MOD_SHIFT)!=0};
        auto focused=m_Focus.lock();
        VansUIPoint caret;
        if (focused && focused->TextCaret(caret) && input.type==Type::KeyDown)
        {
            auto* window=Vans::VansInputManager::Get().GetInputWindow();
            if (window && input.key==KeyCode::Paste)
            {
                auto* value=glfwGetClipboardString(window);
                if (!value) return;
                input.text=value;
            }
            if (window && (input.key==KeyCode::Cut || input.key==KeyCode::Copy))
            {
                auto selected=focused->Selection();
                if (!selected.empty()) glfwSetClipboardString(window,selected.c_str());
            }
        }
        Route(std::move(input));
    }

    void VansUIInputRouter::Add(Document document,const VansUIScreenConfig* config)
    {
        VansUISurface surface{std::move(document)};
        if (config)
        {
            surface.layer=config->layer;
            surface.zOrder=config->zOrder;
            surface.mouse=config->inputPolicy.mouse;
            surface.keyboard=config->inputPolicy.keyboard;
        }
        auto where=std::upper_bound(documents.begin(),documents.end(),surface,[](auto& a,auto& b) {
            return std::tie(a.layer,a.zOrder)<std::tie(b.layer,b.zOrder);
        });
        documents.insert(where,std::move(surface));
    }

    // 同序绘制、逆序命中。新出现的独占层不能让旧焦点或按下捕获继续接收事件。
    bool VansUIInputRouter::Blocks(bool pointer,const Document& target) const
    {
        if (m_Screens.IsModalVisible()) return m_Screens.ModalDocument()!=target;
        for (auto it=documents.rbegin();it!=documents.rend();++it)
        {
            if (!it->document->IsVisible()) continue;
            if (it->document==target) return false;
            const auto mode=pointer ? it->mouse : it->keyboard;
            if (mode==VansUIInputMode::Exclusive || mode==VansUIInputMode::Modal) return true;
        }
        return false;
    }

    void VansUIInputRouter::Route(VansUIInput input)
    {
        auto focus=m_Focus.lock(), capture=m_Capture.lock(), hover=m_Hover.lock();
        if (input.type==Type::Cancel)
        {
            for (auto& surface:documents) surface.document->Dispatch(input);
            Attach(nullptr);
            m_Focus.reset(); m_Capture.reset(); m_Hover.reset();
            mouse=keyboard=false;
            return;
        }
        auto modal=m_Screens.ModalDocument();
        if (modal && !modal->IsVisible()) modal.reset();
        ValidateTargets(focus,capture);
        bool pointer=input.type==Type::Move || input.type==Type::Down || input.type==Type::Up || input.type==Type::Wheel;
        Document target;
        if (pointer) target=capture;
        else target=focus;
        if (target) target->Dispatch(input);
        else if (pointer || (input.type==Type::KeyDown && input.key==KeyCode::Tab))
        {
            // 只有已捕获/获焦的控件能触发点击回调。命中查询期间不调用用户代码。
            for (auto it=documents.rbegin();it!=documents.rend();++it)
            {
                auto doc=it->document;
                if (!doc->IsVisible() || (modal && modal!=doc)) continue;
                auto mode=pointer ? it->mouse : it->keyboard;
                if (!modal && mode==VansUIInputMode::PassThrough) continue;
                if (doc->Dispatch(input)) { target=std::move(doc); break; }
                if (mode==VansUIInputMode::Exclusive || mode==VansUIInputMode::Modal) break;
            }
        }
        if (pointer)
        {
            if (input.type==Type::Down && focus && focus!=target)
            {
                focus->Dispatch({Type::Cancel});
                m_Focus.reset();
            }
            if (hover && hover!=target) hover->Dispatch({Type::Move,{-1,-1}});
            m_Hover=target;
            m_Capture=target && target->Captured() ? target : nullptr;
            mouse=target || Blocks(true);
        }
        if (target && target->Focused()) m_Focus=target;
        keyboard=!m_Focus.expired() || Blocks(false);
    }

    bool VansUIInputRouter::WantsTextInput() const
    {
        auto focus=m_Focus.lock();
        VansUIPoint caret;
        return focus && !Blocks(false,focus) && focus->TextCaret(caret);
    }

    void VansUIInputRouter::ValidateTargets(Document& focus,Document& capture)
    {
        if (focus && (!focus->Focused() || Blocks(false,focus)))
        {
            focus->Dispatch({Type::Cancel});
            focus.reset();
            m_Focus.reset();
            Attach(nullptr);
        }
        if (capture && (!capture->Captured() || Blocks(true,capture)))
        {
            capture->Dispatch({Type::Cancel});
            capture.reset();
            m_Capture.reset();
        }
    }

    void VansUIInputRouter::Update()
    {
        auto focus=m_Focus.lock(), capture=m_Capture.lock(), hover=m_Hover.lock();
        ValidateTargets(focus,capture);
        keyboard=(focus && focus->Focused()) || Blocks(false);
        mouse=(hover && hover->IsVisible()) || Blocks(true);
        VansUIPoint caret;
        double x=0,y=0;
        auto* window=Vans::VansInputManager::Get().GetInputWindow();
        if (!focus || !window || !focus->TextCaret(caret) || !viewport.TransformViewToMouse(caret.x,caret.y,x,y))
        { Attach(nullptr); return; }
        auto hwnd=glfwGetWin32Window(window);
        Attach(hwnd);
        if (auto context=ImmGetContext(hwnd))
        {
            POINT point{LONG(std::round(x)),LONG(std::round(y))};
            CANDIDATEFORM candidate{0,CFS_CANDIDATEPOS,point,{}};
            COMPOSITIONFORM composition{CFS_POINT,point,{}};
            ImmSetCandidateWindow(context,&candidate);
            ImmSetCompositionWindow(context,&composition);
            ImmReleaseContext(hwnd,context);
        }
    }
}
