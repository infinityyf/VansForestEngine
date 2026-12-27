#include "VansRenderTexturePreviewSession.h"
#include "../../../EditorBackend/VansGUIBackEnd.h"
#include "VansEditorPreviewRegistry.h"
#include "../../RenderCore/VulkanCore/VansVKDevice.h"
#include "../../RenderCore/VulkanCore/VansVKRenderTexturePreview.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace Vans::EditorAPI
{
namespace
{
using namespace VansGraphics;
bool SameView(const RenderTexturePreviewViewSpec& a,const RenderTexturePreviewViewSpec& b)
{
    return a.layer==b.layer && a.mipLevel==b.mipLevel && a.channel==b.channel && a.minimum==b.minimum &&
        a.maximum==b.maximum && a.exposure==b.exposure && a.gamma==b.gamma && a.previousFrame==b.previousFrame && a.opaque==b.opaque;
}
bool ValidView(const std::string& key,const RenderTexturePreviewViewSpec& view)
{
    return !key.empty()&&key.size()<=512&&std::isfinite(view.minimum)&&std::isfinite(view.maximum)&&std::isfinite(view.exposure)&&std::isfinite(view.gamma)&&
        view.maximum>view.minimum&&view.gamma>0&&view.gamma<=16&&view.exposure>=-32&&view.exposure<=32&&static_cast<unsigned>(view.channel)<=4;
}
std::string FormatName(VkFormat format)
{
    switch(format) {
    case VK_FORMAT_R8_UNORM:return "R8_UNORM"; case VK_FORMAT_R8G8B8A8_UNORM:return "RGBA8_UNORM";
    case VK_FORMAT_R16G16B16A16_SFLOAT:return "RGBA16_FLOAT";case VK_FORMAT_R32G32B32A32_SFLOAT:return "RGBA32_FLOAT";
    case VK_FORMAT_D32_SFLOAT:return "D32_FLOAT"; case VK_FORMAT_R32_SFLOAT:return "R32_FLOAT";
    case VK_FORMAT_R32_UINT:return "R32_UINT";case VK_FORMAT_R32_SINT:return "R32_SINT";
    default:return "VkFormat "+std::to_string(format);
    }
}
}
struct VansRenderTexturePreviewSession::State
{
    struct Subscription
    {
        std::uint64_t id;
        std::string key;
        RenderTexturePreviewViewSpec view;
        std::shared_ptr<VansVKRenderTexturePreview::Cache> cache;
        std::shared_ptr<IVansRenderFrameTextureBinding> binding;
        std::uint64_t boundGeneration = 0;
        RenderTextureDiagnosticGroup group = RenderTextureDiagnosticGroup::None;
        bool manual = false, seenThisFrame = false;
    };
    VansVKDevice& device;
    std::shared_ptr<VansEditorPreviewRegistry> registry;
    VansVKRenderTexturePreview backend;
    State(VansVKDevice& device, VansRenderSystem& renderSystem,
          std::shared_ptr<VansEditorPreviewRegistry> sink, std::filesystem::path shaderRoot,
          std::filesystem::path artifactRoot)
        : device(device), registry(std::move(sink)),
          backend(device, renderSystem, registry, std::move(shaderRoot), std::move(artifactRoot)) {}
    mutable std::map<std::uint64_t,Subscription> subscriptions;
    std::uint64_t Add(const std::string& key, const RenderTexturePreviewViewSpec& view,
        RenderTextureDiagnosticGroup group, bool manual)
    {
        const auto sameView = std::find_if(subscriptions.begin(), subscriptions.end(), [&](const auto& item)
        {
            return item.second.key == key && SameView(item.second.view, view);
        });
        auto cache = sameView != subscriptions.end() ? sameView->second.cache : backend.CreateCache();
        const auto id = registry->ReserveRegistrationId();
        subscriptions.emplace(id, Subscription{id, key, view, std::move(cache), {}, 0, group, manual});
        if (manual)
            ++manualCount;
        return id;
    }

    std::size_t manualCount = 0;
    RenderTexturePreview MakePreview(Subscription& subscription, const VansRuntimeRenderTextureInfo* source) const
    {
        RenderTexturePreview preview;
        preview.registration=subscription.id;
        preview.id=static_cast<RenderTextureId>(subscription.id);
        preview.resourceKey=subscription.key;
        if (!source)
        {
            preview.name=subscription.key;
            preview.status="missing";
            return preview;
        }
        preview.name=source->name;preview.width=std::max(1u,source->width>>std::min(subscription.view.mipLevel,31u));
        preview.height=std::max(1u,source->height>>std::min(subscription.view.mipLevel,31u));preview.generation=source->generation;preview.status=source->status;
        preview.format = FormatName(source->format);
        if(subscription.view.layer>=source->layers || subscription.view.mipLevel>=source->mips)preview.status="Layer or mip is out of range";
        else if(subscription.view.previousFrame&&!source->previousAvailable)preview.status="previousFrame unavailable";
        else if(source->initialized&&source->width&&subscription.view.layer<source->layers&&subscription.view.mipLevel<source->mips)
        {
            if(!subscription.binding||subscription.boundGeneration!=source->generation)
            {
                if(subscription.binding&&m_GUIBackEnd)m_GUIBackEnd->UnregisterFrameTextureBinding(subscription.binding.get());
                subscription.binding.reset();
                auto binding = backend.CreateFrameBinding(
                    subscription.cache, subscription.key, subscription.view, source->generation);
                if (m_GUIBackEnd && m_GUIBackEnd->RegisterFrameTextureBinding(binding.get(), binding))
                {
                    subscription.binding = std::move(binding);
                    subscription.boundGeneration = source->generation;
                }
            }
            preview.texture=subscription.binding.get();
            auto status = backend.ReadStatus(*subscription.cache);
            preview.status = std::move(status.message);
            preview.frameSerial = status.frameSerial;
        }
        return preview;
    }
};
VansRenderTexturePreviewSession::VansRenderTexturePreviewSession(VansVKDevice& device,VansRenderSystem& renderSystem, std::shared_ptr<VansEditorPreviewRegistry> registry,
    std::filesystem::path shaderRoot,std::filesystem::path artifactRoot)
    :m_State(std::make_unique<State>(device, renderSystem, std::move(registry), std::move(shaderRoot), std::move(artifactRoot))) {}
VansRenderTexturePreviewSession::~VansRenderTexturePreviewSession(){Clear();}
std::vector<RenderTextureSourceInfo> VansRenderTexturePreviewSession::Sources(const RenderTextureSearch& search) const
{
    using Group = RenderTextureDiagnosticGroup;
    constexpr std::uint32_t groups = static_cast<std::uint32_t>(Group::GBuffer)
        | static_cast<std::uint32_t>(Group::WaterGBuffer) | static_cast<std::uint32_t>(Group::Water)
        | static_cast<std::uint32_t>(Group::Spline) | static_cast<std::uint32_t>(Group::RenderDebug)
        | static_cast<std::uint32_t>(Group::Hair) | static_cast<std::uint32_t>(Group::DirectionalShadow);
    const auto sources = m_State->device.QueryRuntimeRenderTextures(groups);
    std::vector<RenderTextureSourceInfo> result;
    for (const auto& source : *sources)
        if (search.name.empty() || source.name.find(search.name) != std::string::npos ||
            source.key.find(search.name) != std::string::npos || source.owner.find(search.name) != std::string::npos ||
            source.category.find(search.name) != std::string::npos)
            result.push_back({source.key,source.name,source.category,source.owner,FormatName(source.format),source.status,source.generation,
                source.width,source.height,source.layers,source.mips,source.samples,source.frameSlots,
                source.initialized&&(source.usage&(VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT)),source.previousAvailable});
    return result;
}

std::vector<RenderTexturePreview> VansRenderTexturePreviewSession::DiagnosticPreviews(
    RenderTextureDiagnosticGroup group, std::string_view key, std::uint32_t layer, std::uint32_t mip)
{
    if (group == RenderTextureDiagnosticGroup::None)
        return {};
    if (group == RenderTextureDiagnosticGroup::Hair)
        m_State->device.RequestHairDebugPreview();
    const auto sources = m_State->device.QueryRuntimeRenderTextures(static_cast<std::uint32_t>(group));
    std::vector<const VansRuntimeRenderTextureInfo*> selected;
    for (const auto& source : *sources)
        if (source.diagnosticGroup == group && (key.empty() || source.key == key))
            selected.push_back(&source);
    std::sort(selected.begin(), selected.end(), [](const auto* a, const auto* b)
    {
        return a->displayOrder < b->displayOrder;
    });

    std::vector<RenderTexturePreview> result;
    result.reserve(selected.size());
    for (const auto* source : selected)
    {
        auto view = VansGraphics::VansDefaultTexturePreview(source->key);
        view.layer = source->layers ? std::min(source->layers - 1, key.empty() ? source->displayLayer : layer) : 0;
        view.mipLevel = source->mips ? std::min(source->mips - 1, mip) : 0;
        view.opaque = source->displayOpaque;
        auto& subscriptions = m_State->subscriptions;
        auto subscription = std::find_if(subscriptions.begin(), subscriptions.end(), [&](const auto& item)
        {
            return !item.second.manual && item.second.key == source->key && SameView(item.second.view, view);
        });
        if (subscription == subscriptions.end())
            subscription = subscriptions.find(m_State->Add(source->key, view, group, false));
        subscription->second.seenThisFrame = true;
        result.push_back(m_State->MakePreview(subscription->second, source));
    }
    return result;
}

void VansRenderTexturePreviewSession::FinishDiagnostics()
{
    auto& subscriptions = m_State->subscriptions;
    for (auto it = subscriptions.begin(); it != subscriptions.end();)
    {
        auto& entry = (it++)->second;
        if (entry.manual)
            continue;
        if (entry.seenThisFrame)
            entry.seenThisFrame = false;
        else
            Unregister(entry.id);
    }
}

RenderTexturePreviewRegistrationResult VansRenderTexturePreviewSession::Register(
    const std::string& key, const RenderTexturePreviewViewSpec& view)
{
    if (!ValidView(key,view))
        return {false,0,"Invalid resource key, channel, range, exposure or gamma"};
    if (m_State->manualCount >= 32)
        return {false,0,"Preview subscription limit is 32"};
    const auto snapshot = m_State->device.PeekRuntimeRenderTextures();
    const auto source = std::find_if(snapshot->begin(), snapshot->end(),
        [&](const auto& item) { return item.key == key; });
    const auto group = source != snapshot->end() ? source->diagnosticGroup : RenderTextureDiagnosticGroup::None;
    return {true,m_State->Add(key,view,group,true),{}};
}

void VansRenderTexturePreviewSession::Unregister(std::uint64_t id)
{
    const auto found=m_State->subscriptions.find(id);if(found==m_State->subscriptions.end())return;
    if(found->second.binding&&m_GUIBackEnd)m_GUIBackEnd->UnregisterFrameTextureBinding(found->second.binding.get());
    auto cache = found->second.cache;
    if (found->second.manual)
        --m_State->manualCount;
    m_State->subscriptions.erase(found);
    if(std::none_of(m_State->subscriptions.begin(),m_State->subscriptions.end(),[&](const auto& item){return item.second.cache==cache;}))m_State->backend.RetireCache(std::move(cache));
}
std::vector<RenderTexturePreview> VansRenderTexturePreviewSession::Previews() const
{
    if (!m_State->manualCount)
        return {};
    std::uint32_t groups = 0;
    for (const auto& [id, subscription] : m_State->subscriptions)
        if (subscription.manual)
            groups |= static_cast<std::uint32_t>(subscription.group);
    if (groups & static_cast<std::uint32_t>(RenderTextureDiagnosticGroup::Hair))
        m_State->device.RequestHairDebugPreview();
    const auto sources = m_State->device.QueryRuntimeRenderTextures(groups);
    std::vector<RenderTexturePreview> result;
    result.reserve(m_State->manualCount);
    for (auto& [id,subscription] : m_State->subscriptions)
    {
        if (!subscription.manual)
            continue;
        const auto source = std::find_if(sources->begin(), sources->end(),
            [&](const auto& item) { return item.key == subscription.key; });
        result.push_back(m_State->MakePreview(subscription, source != sources->end() ? &*source : nullptr));
    }
    return result;
}
void VansRenderTexturePreviewSession::Clear(){while(!m_State->subscriptions.empty())Unregister(m_State->subscriptions.begin()->first);}
}
