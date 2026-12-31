#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../../Util/VansProfiler.h"
#include "VansVKBindlessTextureTable.h"
#include "VansTexture.h"

#include <algorithm>
#include <utility>

namespace VansGraphics
{
namespace
{
std::size_t WritableCount(const std::vector<VansTexture*>& textures)
{
    return (std::min)(textures.size(), static_cast<std::size_t>(MAX_BINDLESS_TEXTURES));
}
}

void VansVKBindlessTextureTable::Reset(std::vector<VansTexture*> textures)
{
    ++m_Revision;
    ++m_ContentRevision;
    m_Textures = std::move(textures);
    m_Indices.clear();
    m_MipSignals.clear();
    m_LinkedSlots.clear();
    const auto count = WritableCount(m_Textures);
    for (std::uint32_t i = 0; i < count; ++i)
        if (m_Textures[i])
            m_Indices[m_Textures[i]].push_back(i);
    InvalidateReplicas();
}

void VansVKBindlessTextureTable::Link(const std::vector<VansMaterialTextureBinding>& bindings,
    const VansVKBindlessTextureTable& source)
{
    std::vector<VansTexture*> textures;
    textures.reserve(bindings.size());
    for (const auto& binding : bindings)
    {
        if (const auto* direct = std::get_if<VansTexture*>(&binding))
            textures.push_back(*direct);
        else
        {
            const auto index = std::get<std::uint32_t>(binding);
            textures.push_back(index < source.m_Textures.size() ? source.m_Textures[index] : nullptr);
        }
    }
    Reset(std::move(textures));
    for (std::uint32_t i = 0; i < WritableCount(m_Textures); ++i)
        if (const auto* index = std::get_if<std::uint32_t>(&bindings[i]))
            m_LinkedSlots[*index].push_back(i);
}

void VansVKBindlessTextureTable::RefreshDirectBindings(const std::vector<VansMaterialTextureBinding>& bindings)
{
    if (bindings.size() != m_Textures.size())
        return;
    for (std::uint32_t i = 0; i < WritableCount(m_Textures); ++i)
        if (const auto* direct = std::get_if<VansTexture*>(&bindings[i]))
            ReplaceAlias(i, *direct);
}

void VansVKBindlessTextureTable::UpdateLinkedSlot(std::uint32_t source, VansTexture* texture)
{
    if (const auto slots = m_LinkedSlots.find(source); slots != m_LinkedSlots.end())
        for (const auto index : slots->second)
            ReplaceAlias(index, texture);
}

void VansVKBindlessTextureTable::InvalidateReplicas()
{
    for (const auto& weak : m_Replicas)
        if (const auto replica = weak.lock())
        {
            replica->m_Set = VK_NULL_HANDLE;
            replica->m_Marked.reset();
            replica->m_Dirty.clear();
        }
}

void VansVKBindlessTextureTable::ReuseReplicas(const VansVKBindlessTextureTable& previous)
{
    m_Replicas = previous.m_Replicas;
    if (m_Textures.size() != previous.m_Textures.size())
    {
        InvalidateReplicas();
        return;
    }
    for (std::uint32_t index = 0; index < WritableCount(m_Textures); ++index)
        if (m_Textures[index] != previous.m_Textures[index])
            MarkAliases(&index, 1);
}

void VansVKBindlessTextureTable::Append(VansTexture* texture)
{
    const auto index = static_cast<std::uint32_t>(m_Textures.size());
    m_Textures.push_back(nullptr);
    if (!m_MipSignals.empty()) m_MipSignals.push_back(false);
    ReplaceAlias(index, texture);
}

void VansVKBindlessTextureTable::ReplaceAlias(std::uint32_t index, VansTexture* texture)
{
    auto*& current = m_Textures[index];
    if (current == texture)
        return;
    const auto old = m_Indices.find(current);
    if (old != m_Indices.end())
    {
        auto& indices = old->second;
        indices.erase(std::remove(indices.begin(), indices.end(), index), indices.end());
        if (indices.empty())
            m_Indices.erase(old);
    }
    current = texture;
    if (current)
        m_Indices[current].push_back(index);
    MarkAliases(&index, 1);
}

void VansVKBindlessTextureTable::MarkImageChanged(const VansTexture& texture, bool contentChanged)
{
    const auto indices = m_Indices.find(&texture);
    if (indices != m_Indices.end())
        MarkAliases(indices->second.data(), indices->second.size(), contentChanged);
}

void VansVKBindlessTextureTable::MarkAliases(const std::uint32_t* indices, std::size_t count, bool contentChanged)
{
    ++m_Revision;
    if (contentChanged || (!m_MipSignals.empty() && std::any_of(indices, indices + count,
        [&](std::uint32_t index) { return m_MipSignals[index]; }))) ++m_ContentRevision;
    for (const auto& weak : m_Replicas)
        if (const auto replica = weak.lock(); replica && replica->m_Set)
            for (std::size_t i = 0; i < count; ++i)
            {
                const auto index = indices[i];
                if (replica->m_Marked.test(index))
                    continue;
                replica->m_Dirty.push_back(index);
                replica->m_Marked.set(index);
            }
}

bool VansVKBindlessTextureTable::Apply(VkDevice device, VkDescriptorSet set,
    std::shared_ptr<Replica>& replica, std::uint32_t imageBinding, std::uint32_t samplerBinding)
{
    if (!set)
        return false;

    if (!replica)
    {
        m_Replicas.erase(std::remove_if(m_Replicas.begin(), m_Replicas.end(),
            [](const auto& entry) { return entry.expired(); }), m_Replicas.end());
        replica = std::make_shared<Replica>();
        m_Replicas.push_back(replica);
    }

    replica->m_Revision = m_Revision;
    replica->m_ContentRevision = m_ContentRevision;
    const bool separate = samplerBinding != UINT32_MAX;
    const bool full = replica->m_Set != set || replica->m_ImageBinding != imageBinding ||
        replica->m_SamplerBinding != samplerBinding;
    auto& dirty = replica->m_Dirty;
    if (!full && dirty.empty())
        return true;
    const auto count = full ? WritableCount(m_Textures) : dirty.size();
    if (count != 0)
    {
        VANS_PROFILE_SCOPE("BindlessTextures::WriteDescriptors", Vans::ProfileCategory::RenderPrepare);
        std::sort(dirty.begin(), dirty.end());
        std::vector<VkDescriptorImageInfo> infos;
        std::vector<VkWriteDescriptorSet> writes;
        infos.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto index = full ? static_cast<std::uint32_t>(i) : dirty[i];
            auto* texture = m_Textures[index];
            if (!texture)
                return false;
            auto& image = texture->GetImage();
            const auto view = image.GetImageView();
            const auto sampler = image.GetSampler();
            if (!view || !sampler)
                return false;
            infos.push_back({sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
            if (writes.empty() || index != writes.back().dstArrayElement + writes.back().descriptorCount)
            {
                VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                write.dstSet = set;
                write.dstBinding = imageBinding;
                write.dstArrayElement = index;
                write.descriptorType = separate ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                write.pImageInfo = &infos.back();
                writes.push_back(write);
            }
            ++writes.back().descriptorCount;
        }
        if (separate)
        {
            const auto imageWrites = writes.size();
            for (std::size_t i = 0; i < imageWrites; ++i)
            {
                auto sampler = writes[i];
                sampler.dstBinding = samplerBinding;
                sampler.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
                writes.push_back(sampler);
            }
        }
        vkUpdateDescriptorSets(device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
    }

    replica->m_Set = set;
    replica->m_ImageBinding = imageBinding;
    replica->m_SamplerBinding = samplerBinding;
    dirty.clear();
    replica->m_Marked.reset();
    return true;
}
}
