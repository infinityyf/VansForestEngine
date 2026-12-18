#include "Public/VansUISystem.h"
#include "Public/VansUIComponentRegistry.h"
#include "Public/VansUIResourceRegistry.h"
#include "Public/VansUIScreen.h"
#include "Public/VansUIScreenManager.h"
#include "Public/VansUIEvents.h"
#include "VansUIAssetResolver.h"
#include "Platform/VansUIInputRouter.h"
#include "Platform/VansUIWic.h"
#include "../AssetCore/VansBuiltInAssetCatalog.h"
#include "../ProjectSystem/VansProjectManager.h"
#include "../EventCore/VansEventBus.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"
#include <cassert>

namespace VansRuntime
{
namespace
{
    std::shared_ptr<const VansUIXamlAsset> Resolve(const std::string& id,std::string& error)
    {
        std::string uri;
        Vans::VansAssetGuid guid;
        if (!VansUIAssetResolver::ResolveXamlUri(id,uri,error) || !Vans::VansAssetGuid::TryParse(id,guid)) return {};
        return Vans::VansProjectManager::Get().GetAssetObjectRepository().ResolveLatest<VansUIXamlAsset>(guid);
    }
}

struct VansUISystem::Impl
{
    std::unique_ptr<VansUIScreenManager> m_ScreenManager;
    std::unique_ptr<VansUIInputRouter> input;
    VansUIEnvironment environment;
    std::vector<std::weak_ptr<VansUIRetainedDocument>> previews;
    double time=0;
    std::string lastDocumentError;
};

VansUISystem& VansUISystem::Get()
{
    static VansUISystem instance;
    return instance;
}

bool VansUISystem::Initialize(const VansUIInitDesc& desc)
{
    if (m_Impl) return true;
    m_Impl=std::make_unique<Impl>();
    m_Impl->m_ScreenManager=std::make_unique<VansUIScreenManager>(*this);
    m_Impl->input=std::make_unique<VansUIInputRouter>(*m_Impl->m_ScreenManager);
    SetScreenSize(desc.m_Width,desc.m_Height);
    return true;
}

bool VansUISystem::ApplyGlobalThemeFromMemory(std::string& error)
{
    error.clear();
    if (!m_Impl) { error="UI is not initialized"; return false; }
    auto asset=Resolve(std::string(Vans::VansBuiltInAssetCatalog::BaseThemeGuid),error);
    if (!asset) return false;
    if (asset->blueprint.nodes.empty() || asset->blueprint.nodes.front().kind!=VansUIKind::ResourceDictionary)
    { error="Invalid global UI dictionary"; return false; }
    m_Impl->environment.theme=std::shared_ptr<const VansUIBlueprint>(asset,&asset->blueprint);
    m_Impl->environment.text.reset();
    return true;
}

void VansUISystem::Shutdown()
{
    if (!m_Impl) return;
    VansUIComponentRegistry::Get().CloseAll();
    VansUIResourceRegistry::Get().Clear();
    m_Impl->m_ScreenManager->CloseAll();
    for (auto& surface:m_Impl->input->documents) surface.document->Close();
    for (auto& ref:m_Impl->previews) if (auto doc=ref.lock()) doc->Close();
    m_Impl.reset();
}

void VansUISystem::Update(float deltaTime)
{
    if (!m_Impl) return;
    VANS_PROFILE_SCOPE("RuntimeUI::Update", Vans::ProfileCategory::RuntimeUI);
    double width=0,height=0;
    if (GetViewSize(width,height))
    {
        VANS_PROFILE_SCOPE("RuntimeUI::Prepare", Vans::ProfileCategory::RuntimeUI);
        Vans::VansEventBus::Get().PublishNow(VansUIPrepareEvent{deltaTime,width,height});
    }
    if (!m_Impl) return;
    m_Impl->time+=deltaTime;
    if (!m_Impl->input->documents.empty())
    {
        VANS_PROFILE_SCOPE("RuntimeUI::UpdateDocuments", Vans::ProfileCategory::RuntimeUI);
        for (auto& surface:m_Impl->input->documents) surface.document->Update(m_Impl->time);
    }
    m_Impl->input->Update();
}

std::string VansUISystem::LastDocumentError() const
{
    return m_Impl ? m_Impl->lastDocumentError : "Runtime UI is not initialized";
}

std::shared_ptr<VansUIDocument> VansUISystem::LoadDocument(const std::string& id,VansUIDocumentUsage usage,
    const VansUIScreenConfig* config)
{
    if (!m_Impl) return {};
    m_Impl->lastDocumentError.clear();
    const auto fail=[&](const std::string& reason) -> std::shared_ptr<VansUIDocument> {
        m_Impl->lastDocumentError="asset://"+id+" "+reason;
        VANS_LOG_ERROR("[RuntimeUI] " << m_Impl->lastDocumentError);
        return {};
    };
    std::string error;
    auto asset=Resolve(id,error);
    if (!asset) return fail(error);
    auto& defaults=m_Impl->environment;
    if (!defaults.text) defaults.text=CreateVansUITextService();
    auto env=defaults;
    if (!asset->fonts.empty())
    {
        std::vector<VansUIXamlAsset::Bytes> fonts;
        for (auto& entry:asset->fonts) fonts.push_back(entry.second);
        env.text=CreateVansUITextService(fonts);
    }
    if (!env.text) return fail("Font service failed");
    std::unordered_map<std::string,VansUITexturePtr> textures;
    env.image=[&](const std::string& name) -> VansUITexturePtr {
        auto found=asset->images.find(name);
        if (found==asset->images.end()) return {};
        auto& texture=textures[name];
        if (!texture) texture=DecodeVansUIImage(found->second->data(),found->second->size());
        return texture;
    };
    auto doc=VansUIRetainedDocument::Create(asset->blueprint,"asset://"+id,env,error);
    if (!doc) return fail(error);
    const auto& view = m_Impl->input->viewport;
    doc->SetSize(view.Width(), view.Height());
    if (usage==VansUIDocumentUsage::Scene) m_Impl->input->Add(doc,config);
    else
    {
        auto& previews=m_Impl->previews;
        previews.erase(std::remove_if(previews.begin(),previews.end(),[](auto& p){return p.expired();}),previews.end());
        previews.push_back(doc);
    }
    return doc;
}

std::shared_ptr<VansUIScreen> VansUISystem::LoadScreenPreview(const std::string& screenAssetGuid)
{
    if (!m_Impl || !m_Impl->m_ScreenManager) return nullptr;
    m_Impl->lastDocumentError.clear();
    return m_Impl->m_ScreenManager->LoadScreenPreview(screenAssetGuid);
}

std::shared_ptr<VansUIScreen> VansUISystem::LoadScreen(const std::string& configPath)
{
    if (!m_Impl || !m_Impl->m_ScreenManager) return nullptr;
    return m_Impl->m_ScreenManager->LoadScreen(configPath);
}

std::shared_ptr<VansUIScreen> VansUISystem::LoadScreen(
    const std::string& configPath,
    std::shared_ptr<VansUIViewModel> vm)
{
    if (!m_Impl || !m_Impl->m_ScreenManager) return nullptr;
    return m_Impl->m_ScreenManager->LoadScreen(configPath, std::move(vm));
}

bool VansUISystem::PreloadScreen(const std::string& configPath)
{
    if (!m_Impl || !m_Impl->m_ScreenManager) return false;
    return m_Impl->m_ScreenManager->PreloadScreen(configPath);
}

void VansUISystem::ReleaseScreen(const std::string& configPath)
{
    if (!m_Impl || !m_Impl->m_ScreenManager) return;
    m_Impl->m_ScreenManager->ReleaseScreen(configPath);
}

std::shared_ptr<VansUIScreen> VansUISystem::ReloadScreen(
    const std::string& configPath,
    std::shared_ptr<VansUIViewModel> vm)
{
    if (!m_Impl || !m_Impl->m_ScreenManager) return nullptr;
    return m_Impl->m_ScreenManager->ReloadScreen(configPath, std::move(vm));
}

void VansUISystem::CloseScreen(VansUIHandleId screenId)
{
    if (!m_Impl || !m_Impl->m_ScreenManager) return;
    m_Impl->m_ScreenManager->CloseScreen(screenId);
}

void VansUISystem::CloseScreenByName(const std::string& name)
{
    if (!m_Impl || !m_Impl->m_ScreenManager) return;
    m_Impl->m_ScreenManager->CloseScreenByName(name);
}


void VansUISystem::UnloadDocument(const std::shared_ptr<VansUIDocument>& document)
{
    auto doc=std::dynamic_pointer_cast<VansUIRetainedDocument>(document);
    if (!doc || !m_Impl) return;
    doc->Close();
    auto& docs=m_Impl->input->documents;
    docs.erase(std::remove_if(docs.begin(),docs.end(),[&](auto& entry){ return entry.document==doc; }),docs.end());
}

void VansUISystem::SetScreenSize(uint32_t width,uint32_t height)
{
    if (!m_Impl) return;
    auto& input = *m_Impl->input;
    if (input.viewport.Width() == width && input.viewport.Height() == height) return;
    input.viewport.SetOutputSize(width, height);
    for (auto& surface:input.documents) surface.document->SetSize(width,height);
}

void VansUISystem::SetSceneViewport(float x,float y,float w,float h)
{
    if (m_Impl) m_Impl->input->viewport.SetSceneViewport(x,y,w,h);
}

bool VansUISystem::TransformMouseToView(double rawX,double rawY,double& x,double& y) const
{
    return m_Impl && m_Impl->input->viewport.TransformMouseToView(rawX,rawY,x,y);
}
bool VansUISystem::GetViewSize(double& w,double& h) const
{
    return m_Impl && m_Impl->input->viewport.GetViewSize(w,h);
}
VansUIScreenManager& VansUISystem::GetScreenManager()
{
    assert(m_Impl && m_Impl->m_ScreenManager);
    return *m_Impl->m_ScreenManager;
}
bool VansUISystem::WantsMouse() const { return m_Impl && m_Impl->input->mouse; }
bool VansUISystem::WantsKeyboard() const { return m_Impl && m_Impl->input->keyboard; }
bool VansUISystem::WantsTextInput() const { return m_Impl && m_Impl->input->WantsTextInput(); }
bool VansUISystem::IsInitialized() const { return !!m_Impl; }

void VansUISystem::CollectFrames(VansUIFrameList& output) const
{
    output.clear();
    if (!m_Impl || m_Impl->input->documents.empty()) return;
    VANS_PROFILE_SCOPE("RuntimeUI::CollectFrames", Vans::ProfileCategory::RuntimeUI);
    auto modal=m_Impl->m_ScreenManager->ModalDocument();
    for (auto& surface:m_Impl->input->documents)
        if (surface.document!=modal)
            if (auto frame=surface.document->Frame()) output.push_back(std::move(frame));
    if (auto doc=std::dynamic_pointer_cast<VansUIRetainedDocument>(modal))
        if (auto frame=doc->Frame()) output.push_back(std::move(frame));
}

VansUIFramePtr VansUISystem::PreparePreview(const std::shared_ptr<VansUIDocument>& document,
    uint32_t width,uint32_t height,double time)
{
    auto doc=std::dynamic_pointer_cast<VansUIRetainedDocument>(document);
    if (!doc) return {};
    doc->SetSize(width,height);
    doc->Update(time);
    return doc->Frame();
}
}
