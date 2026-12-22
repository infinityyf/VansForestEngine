#include "VansRuntimeRenderTextureCatalog.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../Util/VansWorldTextureWindow.h"
#include <algorithm>
#include <unordered_set>

namespace VansGraphics
{
bool VansRuntimeRenderTextureCatalog::RegisterSource(Source source,std::string& error)
{
    VANS_ASSERT_RENDER_THREAD();
    if (source.key.rfind("external:",0)!=0 || source.key.size()<=9 || source.key.size()>512 || source.name.empty() ||
        source.owner.empty() || !source.ownerGeneration || source.images.empty() || source.images.size()>2 ||
        static_cast<unsigned>(source.slots)>static_cast<unsigned>(VansRenderTextureSlotBinding::GBuffer) ||
        (source.slots==VansRenderTextureSlotBinding::Single && source.images.size()!=1) ||
        (source.currentSlot!=UINT32_MAX && source.currentSlot>=source.images.size()) ||
        (source.previousSlot!=UINT32_MAX && source.previousSlot>=source.images.size()) ||
        (source.history && source.images.size()<2) ||
        (!source.history && source.previousSlot!=UINT32_MAX) ||
        (source.history && source.currentSlot!=UINT32_MAX && source.currentSlot==source.previousSlot) ||
        source.key.find('\0')!=std::string::npos)
    { error="External preview source requires a unique external: key, owner generation and valid frame slots"; return false; }
    if (m_RegisteredSources.count(source.key)) {error="Preview source key already registered; unregister the old generation first";return false;}
    if (source.worldRect)
    {
        Vans::VansWorldTextureWindow window;window.worldRect=*source.worldRect;
        glm::vec4 rectangle;std::array<std::int64_t,2> origin;
        if (!Vans::ResolveWorldTextureWindow(window,{},rectangle,origin))
        {error="Runtime texture world rectangle must be finite and positive";return false;}
    }
    for (auto* image:source.images) if (!image || !image->GetImage()) {error="Preview source has no allocated image";return false;}
    const auto& first=source.images.front()->GetImageCreateInfo();
    std::unordered_set<VkImage> identities;
    for (auto* image:source.images)
    {
        const auto& value=image->GetImageCreateInfo();
        if (!identities.insert(image->GetImage()).second || value.format!=first.format || value.usage!=first.usage ||
            value.imageType!=first.imageType || value.extent.width!=first.extent.width || value.extent.height!=first.extent.height ||
            value.extent.depth!=first.extent.depth || value.arrayLayers!=first.arrayLayers || value.mipLevels!=first.mipLevels || value.samples!=first.samples)
        {error="Preview physical slots must be distinct images with the same format, extent, layers, mips, samples and usage";return false;}
    }
    const auto key=source.key; m_RegisteredSources.emplace(key,std::move(source)); error.clear(); return true;
}
void VansRuntimeRenderTextureCatalog::UnregisterSource(const std::string& key)
{
    VANS_ASSERT_RENDER_THREAD();
    if (!m_RegisteredSources.erase(key))
        return;
    m_Entries.erase(key);
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (std::none_of(m_Snapshot->begin(), m_Snapshot->end(),
        [&](const auto& info) { return info.key == key; }))
        return;
    auto snapshot = std::make_shared<BrowserEntries>();
    snapshot->reserve(m_Snapshot->size() - 1);
    for (const auto& info : *m_Snapshot)
        if (info.key != key)
            snapshot->push_back(info);
    m_Snapshot = std::move(snapshot);
}

void VansRuntimeRenderTextureCatalog::Publish(
    std::vector<Source> sources, std::uint64_t epoch, bool publishBrowserMetadata)
{
    VANS_ASSERT_RENDER_THREAD();
    sources.reserve(sources.size() + m_RegisteredSources.size());
    for (const auto& [key, source] : m_RegisteredSources)
        sources.push_back(source);

    ++m_Publication;
    for (auto& source : sources)
    {
        if (source.key.empty())
            continue;
        auto& entry = m_Entries[source.key];
        if (entry.publication == m_Publication)
            continue;
        entry.publication = m_Publication;
        auto& info = entry.info;

        bool changed = !info.generation || entry.epoch != epoch ||
            entry.source.ownerGeneration != source.ownerGeneration || entry.source.weightedKaris != source.weightedKaris ||
            entry.allocationRevisions.size() != source.images.size();
        entry.allocationRevisions.resize(source.images.size());
        bool initialized = false;
        const VkImageCreateInfo* imageInfo = nullptr;
        for (std::size_t slot = 0; slot < source.images.size(); ++slot)
        {
            auto* image = source.images[slot];
            const auto allocation = image ? image->GetAllocationRevision() : 0;
            changed |= entry.allocationRevisions[slot] != allocation;
            entry.allocationRevisions[slot] = allocation;
            if (allocation && !initialized)
            {
                imageInfo = &image->GetImageCreateInfo();
                initialized = source.initialized && image->GetImageLayout() != VK_IMAGE_LAYOUT_UNDEFINED;
            }
        }
        const bool previousAvailable = source.history && source.initialized &&
            source.previousSlot < source.images.size() && source.images[source.previousSlot] &&
            source.images[source.previousSlot]->GetImageLayout() != VK_IMAGE_LAYOUT_UNDEFINED;
        const auto width = imageInfo ? imageInfo->extent.width : 0u;
        const auto height = imageInfo ? imageInfo->extent.height : 0u;
        const auto layers = imageInfo ? imageInfo->arrayLayers : 0u;
        const auto mips = imageInfo ? imageInfo->mipLevels : 0u;
        const auto samples = imageInfo ? static_cast<std::uint32_t>(imageInfo->samples) : 0u;
        const auto format = imageInfo ? imageInfo->format : VK_FORMAT_UNDEFINED;
        const auto usage = imageInfo ? imageInfo->usage : VkImageUsageFlags{0};
        if (changed || info.initialized != initialized || info.previousAvailable != previousAvailable ||
            info.history != source.history || info.name != source.name || info.category != source.category ||
            info.owner != source.owner || info.width != width || info.height != height ||
            info.layers != layers || info.mips != mips || info.samples != samples ||
            info.format != format || info.usage != usage ||
            info.diagnosticGroup != source.diagnosticGroup || info.displayOrder != source.displayOrder ||
            info.displayLayer != source.displayLayer || info.displayOpaque != source.displayOpaque)
        {
            if (changed)
                info.generation = ++m_Generation;
            info.key = source.key;
            info.name = source.name;
            info.category = source.category;
            info.owner = source.owner;
            info.frameSlots = static_cast<std::uint32_t>(source.images.size());
            info.history = source.history;
            info.initialized = initialized;
            info.previousAvailable = previousAvailable;
            info.width = width;
            info.height = height;
            info.layers = layers;
            info.mips = mips;
            info.samples = samples;
            info.format = format;
            info.usage = usage;
            info.diagnosticGroup = source.diagnosticGroup;
            info.displayLayer = source.displayLayer;
            info.displayOrder = source.displayOrder;
            info.displayOpaque = source.displayOpaque;
            info.status = !width ? "notCreated" : !initialized ? "notProduced" :
                !(usage & (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
                    ? "usageDisallowsPreview" : "available";
            m_BrowserMetadataDirty = true;
        }

        // Current/previous slot and world rectangle belong to the producer's
        // latest accepted output, even when all browser metadata is stable.
        entry.source = std::move(source);
        entry.epoch = epoch;
    }
    for (auto it = m_Entries.begin(); it != m_Entries.end();)
    {
        const bool keepDiagnostics = !publishBrowserMetadata && it->second.epoch == epoch &&
            it->second.info.diagnosticGroup != VansRenderTextureDiagnosticGroup::None;
        if (it->second.publication == m_Publication || keepDiagnostics)
            ++it;
        else
        {
            it = m_Entries.erase(it);
            m_BrowserMetadataDirty = true;
        }
    }
    if (!publishBrowserMetadata || !m_BrowserMetadataDirty)
        return;
    auto snapshot = std::make_shared<BrowserEntries>();
    snapshot->reserve(m_Entries.size());
    for (const auto& [key, entry] : m_Entries)
        snapshot->push_back(entry.info);
    std::sort(snapshot->begin(), snapshot->end(),
        [](const auto& a, const auto& b) { return a.key < b.key; });
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Snapshot = std::move(snapshot);
    }
    m_BrowserMetadataDirty = false;
}

void VansRuntimeRenderTextureCatalog::AnnotateAllocationDiagnostics() const
{
    VANS_ASSERT_RENDER_THREAD();
    std::vector<const Source*> sources;
    for (const auto& [key, entry] : m_Entries) sources.push_back(&entry.source);
    std::sort(sources.begin(), sources.end(), [](const auto* a,const auto* b) {return a->key < b->key;});
    for (const auto* source : sources)
        for (std::size_t slot = 0; slot < source->images.size(); ++slot)
            if (auto* image = source->images[slot])
            {
                const auto name = "RenderTarget/" + source->category + "/" + source->owner + "/" +
                    source->key + "/" + std::to_string(slot);
                // 借用视图可能指向已命名的纹理或同一物理图像，保留原始资源归属。
                image->SetAllocationDiagnosticName(name.c_str(), false);
            }
}

VansRuntimeRenderTextureCatalog::BrowserSnapshot VansRuntimeRenderTextureCatalog::CaptureSnapshot() const
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_Snapshot;
}

VansVKImage* VansRuntimeRenderTextureCatalog::Resolve(const std::string& key,std::uint64_t generation,std::uint32_t frameSlot,std::uint32_t gbufferSlot,bool previousFrame,bool* weightedKaris)
{
    VANS_ASSERT_RENDER_THREAD();
    const auto found = m_Entries.find(key);
    if (found == m_Entries.end() || found->second.info.generation != generation || !found->second.info.initialized) return nullptr;
    const auto& source = found->second.source;
    if (previousFrame && !found->second.info.previousAvailable) return nullptr;
    const auto slot = previousFrame ? source.previousSlot : source.currentSlot != UINT32_MAX ? source.currentSlot :
        source.slots == VansRenderTextureSlotBinding::Single ? 0u : source.slots == VansRenderTextureSlotBinding::GBuffer ? gbufferSlot : frameSlot;
    if (slot >= source.images.size()) return nullptr;
    if (weightedKaris) *weightedKaris = source.weightedKaris;
    auto* image = source.images[slot];
    return image && image->GetImage() && image->GetImageLayout() != VK_IMAGE_LAYOUT_UNDEFINED ? image : nullptr;
}
VansResolvedRenderTexture VansRuntimeRenderTextureCatalog::ResolveSampled(const std::string& key,
    std::uint32_t frameSlot, std::uint32_t gbufferSlot)
{
    VANS_ASSERT_RENDER_THREAD();
    const auto found=m_Entries.find(key);
    if (found==m_Entries.end() ||
        found->second.info.diagnosticGroup != VansRenderTextureDiagnosticGroup::None)
        return {};
    const auto& entry=found->second;
    auto* image=Resolve(key,entry.info.generation,frameSlot,gbufferSlot);
    if (!image) return {};
    const auto& create=image->GetImageCreateInfo();
    if (!(create.usage&VK_IMAGE_USAGE_SAMPLED_BIT) || create.samples!=VK_SAMPLE_COUNT_1_BIT ||
        create.imageType!=VK_IMAGE_TYPE_2D || create.arrayLayers!=1 ||
        image->GetImageAspect()!=VK_IMAGE_ASPECT_COLOR_BIT || !image->GetSampler() ||
        (image->GetImageLayout()!=VK_IMAGE_LAYOUT_GENERAL && image->GetImageLayout()!=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)) return {};
    const auto& source=entry.source;
    const auto slot=source.currentSlot!=UINT32_MAX?source.currentSlot:
        source.slots==VansRenderTextureSlotBinding::Single?0u:
        source.slots==VansRenderTextureSlotBinding::GBuffer?gbufferSlot:frameSlot;
    return {image, key + "/slot" + std::to_string(slot), source.worldRect, entry.info.generation};
}
void VansRuntimeRenderTextureCatalog::Clear()
{
    m_Entries.clear();
    m_RegisteredSources.clear();
    m_BrowserMetadataDirty = false;
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Snapshot = std::make_shared<const BrowserEntries>();
}
}
