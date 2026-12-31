#pragma once

#include "VansDescriptorSetLayouts.h"

#include <bitset>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <variant>
#include <vector>

namespace VansGraphics
{
class VansTexture;

using VansMaterialTextureBinding = std::variant<VansTexture*, std::uint32_t>;

// Views can use direct textures or link descriptor slots to the material table.
// Every safe descriptor set keeps its own pending writes.
class VansVKBindlessTextureTable
{
public:
    class Replica
    {
        friend class VansVKBindlessTextureTable;
        VkDescriptorSet m_Set = VK_NULL_HANDLE;
        std::uint32_t m_ImageBinding = UINT32_MAX, m_SamplerBinding = UINT32_MAX;
        std::bitset<MAX_BINDLESS_TEXTURES> m_Marked;
        std::vector<std::uint32_t> m_Dirty;
        std::uint64_t m_Revision = 0, m_ContentRevision = 0;
    public:
        std::uint64_t Revision() const { return m_Revision; }
        std::uint64_t ContentRevision() const { return m_ContentRevision; }
    };

    void Reset(std::vector<VansTexture*> textures);
    void Link(const std::vector<VansMaterialTextureBinding>& bindings, const VansVKBindlessTextureTable& source);
    void RefreshDirectBindings(const std::vector<VansMaterialTextureBinding>& bindings);
    void UpdateLinkedSlot(std::uint32_t source, VansTexture* texture);
    void Append(VansTexture* texture);
    void ReplaceAlias(std::uint32_t index, VansTexture* texture);
    // A level-zero sample can change visibility or radiance after a same-file mip swap.
    void TrackMipSignal(std::uint32_t index)
    {
        if (m_MipSignals.empty()) m_MipSignals.resize(m_Textures.size());
        m_MipSignals.at(index) = true;
    }
    void MarkImageChanged(const VansTexture& texture, bool contentChanged = true);
    std::uint64_t ContentRevision() const { return m_ContentRevision; }
    bool UsesTexture(const VansTexture& texture) const { return m_Indices.count(&texture) != 0; }
    void InvalidateReplicas();
    void ReuseReplicas(const VansVKBindlessTextureTable& previous);
    bool Apply(VkDevice device, VkDescriptorSet set, std::shared_ptr<Replica>& replica,
        std::uint32_t imageBinding = GLOBAL_BINDING_BINDLESS_TEXTURES, std::uint32_t samplerBinding = UINT32_MAX);

    const std::vector<VansTexture*>& Textures() const { return m_Textures; }

private:
    void MarkAliases(const std::uint32_t* indices, std::size_t count, bool contentChanged = true);

    std::uint64_t m_Revision = 0, m_ContentRevision = 0;
    std::vector<VansTexture*> m_Textures;
    std::vector<bool> m_MipSignals;
    std::unordered_map<const VansTexture*, std::vector<std::uint32_t>> m_Indices;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> m_LinkedSlots;
    std::vector<std::weak_ptr<Replica>> m_Replicas;
};
}
