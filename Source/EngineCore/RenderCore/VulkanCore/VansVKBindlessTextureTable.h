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
        std::bitset<MAX_BINDLESS_TEXTURES> m_Marked;
        std::vector<std::uint32_t> m_Dirty;
    };

    void Reset(std::vector<VansTexture*> textures);
    void Link(const std::vector<VansMaterialTextureBinding>& bindings, const VansVKBindlessTextureTable& source);
    void RefreshDirectBindings(const std::vector<VansMaterialTextureBinding>& bindings);
    void UpdateLinkedSlot(std::uint32_t source, VansTexture* texture);
    void ReplaceAlias(std::uint32_t index, VansTexture* texture);
    void MarkImageChanged(const VansTexture& texture);
    bool UsesTexture(const VansTexture& texture) const { return m_Indices.count(&texture) != 0; }
    void InvalidateReplicas();
    void ReuseReplicas(const VansVKBindlessTextureTable& previous);
    bool Apply(VkDevice device, VkDescriptorSet set, std::shared_ptr<Replica>& replica);

    const std::vector<VansTexture*>& Textures() const { return m_Textures; }

private:
    void MarkAliases(const std::uint32_t* indices, std::size_t count);

    std::vector<VansTexture*> m_Textures;
    std::unordered_map<const VansTexture*, std::vector<std::uint32_t>> m_Indices;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> m_LinkedSlots;
    std::vector<std::weak_ptr<Replica>> m_Replicas;
};
}
