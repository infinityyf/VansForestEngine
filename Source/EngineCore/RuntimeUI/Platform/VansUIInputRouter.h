#pragma once
#include "../Core/VansUIRetainedDocument.h"
#include "../Public/VansUIViewport.h"
#include "../Public/VansUIScreenConfig.h"
#include "../../EventCore/VansEventConnection.h"
#include <vector>

namespace VansRuntime
{
    class VansUIScreenManager;
    class VansUIInputRouter
    {
    public:
        using Document=std::shared_ptr<VansUIRetainedDocument>;
        explicit VansUIInputRouter(VansUIScreenManager& screens);
        ~VansUIInputRouter();
        void Update();
        void Route(VansUIInput input);
        bool WantsTextInput() const;
        struct VansUISurface
        {
            Document document;
            VansUIScreenLayer layer=VansUIScreenLayer::Screen;
            int zOrder=0;
            VansUIInputMode mouse=VansUIInputMode::ConsumeIfHit;
            VansUIInputMode keyboard=VansUIInputMode::ConsumeIfHit;
        };
        void Add(Document document,const VansUIScreenConfig* config=nullptr);
        std::vector<VansUISurface> documents;
        VansUIViewport viewport;
        bool mouse=false, keyboard=false;
    private:
        bool Blocks(bool pointer,const Document& target={}) const;
        void Pointer(VansUIInputType type,double x,double y,float wheel=0,bool shift=false);
        void Key(int key,int action,int mods);
        void Attach(void* window);
        void ValidateTargets(Document& focus,Document& capture);
        VansUIScreenManager& m_Screens;
        Vans::VansScopedEventConnections m_Connections;
        void* m_Window=nullptr;
        std::weak_ptr<VansUIRetainedDocument> m_Focus,m_Capture,m_Hover;
    };
}
