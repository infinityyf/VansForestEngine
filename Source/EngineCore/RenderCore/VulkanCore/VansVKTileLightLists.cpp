#include "VansVKTileLightLists.h"

#include "../../../../EngineAssets/Shaders/TileLight/TileLightBuildShared.h"
#include "../VansShaderManager.h"
#include "VansDescriptorSetLayouts.h"
#include "VansShader.h"
#include "VansVKCommandBuffer.h"
#include "VansVKDescriptorManager.h"
#include <algorithm>
#include <stdexcept>

namespace VansGraphics
{
    void VansVKTileLightLists::Initialize(VkDevice& device, VkExtent2D extent, std::uint32_t count, bool rect)
    {
        m_WordsPerTile = TILE_LIGHT_WORDS_PER_TILE - (rect ? 0 : TILE_LIGHT_RECT_WORDS);
    m_Grid = { (extent.width + TILE_LIGHT_TILE_SIZE - 1) / TILE_LIGHT_TILE_SIZE,
            (extent.height + TILE_LIGHT_TILE_SIZE - 1) / TILE_LIGHT_TILE_SIZE };
        const std::array<std::uint32_t, 4> params{m_Grid.width, m_Grid.height, m_Grid.width * m_Grid.height, 0u};
        m_Shader = VansShaderManager::Get().FindComputeShader("TileLightBuild");
        if (!m_Shader || !m_Params.CreatVulkanBuffer(device, sizeof(params), VK_FORMAT_R32_SFLOAT,
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
            !m_Params.SetBufferData(params.data(), 0, sizeof(params)) || !GrowAtIdle(device, count))
        {
            ReleaseAtIdle(device);
            throw std::runtime_error("TileLight initialization failed");
        }
    }

    bool VansVKTileLightLists::GrowAtIdle(VkDevice& device, std::uint32_t count)
    {
        if (!m_Shader || count <= m_Sets.size()) return true;
        const auto first = static_cast<std::uint32_t>(m_Sets.size());
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        std::vector<VkDescriptorSet> added;
        if (!m_Layout)
            VansDescriptorSetLayoutFactory::CreateAndAllocate_TileLightBuild(m_Layout, added, count);
        else if (!descriptors->AllocateDescriptorSet(std::vector<VkDescriptorSetLayout>(count - first, m_Layout),
            added, VansDescriptorLifetimeRole::PassPersistent)) return false;
        if (added.size() != count - first) return false;
        m_Sets.insert(m_Sets.end(), added.begin(), added.end());
        const auto storage = [&](VansVKBuffer& buffer, VkDeviceSize words) {
            return buffer.CreatVulkanBuffer(device, words * sizeof(std::uint32_t), VK_FORMAT_R32_SFLOAT,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        };
        const VkDeviceSize tiles = m_Grid.width * m_Grid.height;
        for (auto slot = first; slot < count; ++slot)
        {
            auto& frame = m_Frames.at(slot);
            if (!storage(frame.header, tiles * TILE_LIGHT_HEADER_WORD_COUNT) ||
                !storage(frame.indices, tiles * m_WordsPerTile) ||
                !storage(frame.projectedLights, (LIGHT_MAX_POINT_COUNT + LIGHT_MAX_SPOT_COUNT + LIGHT_MAX_RECT_COUNT)
                    * TILE_LIGHT_PROJECTED_WORD_COUNT))
            {
                TrimAtIdle(device, first);
                return false;
            }
            const auto set = m_Sets[slot];
            const auto read = GetReadBindings(slot);
            descriptors->BeginDescriptorUpdate();
            descriptors->WriteBufferDescriptor(set, TILE_BUILD_BINDING_GRID, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {read.header});
            descriptors->WriteBufferDescriptor(set, TILE_BUILD_BINDING_INDICES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {read.indices});
            descriptors->WriteBufferDescriptor(set, TILE_BUILD_BINDING_PROJECTED_LIGHTS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{frame.projectedLights.GetNativeBuffer(), 0, frame.projectedLights.GetBufferSize()}});
            descriptors->WriteBufferDescriptor(set, TILE_BUILD_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                {{m_Params.GetNativeBuffer(), 0, m_Params.GetBufferSize()}});
            descriptors->CommitDescriptorUpdates();
        }
        return true;
    }

    void VansVKTileLightLists::TrimAtIdle(VkDevice& device, std::uint32_t count)
    {
        if (count >= m_Sets.size()) return;
        std::vector<VkDescriptorSet> retired(m_Sets.begin() + count, m_Sets.end());
        VansVKDescriptorManager::GetInstance()->DestroyDescriptorSet(retired);
        for (auto slot = count; slot < m_Sets.size(); ++slot)
        {
            auto& frame = m_Frames[slot];
            frame.header.DestroyVulkanBuffer(device);
            frame.indices.DestroyVulkanBuffer(device);
            frame.projectedLights.DestroyVulkanBuffer(device);
        }
        m_Sets.resize(count);
    }

    void VansVKTileLightLists::ReleaseAtIdle(VkDevice& device)
    {
        TrimAtIdle(device, 0);
        VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(m_Layout);
        m_Params.DestroyVulkanBuffer(device);
        m_Shader = nullptr;
    }

    VansVKTileLightLists::ReadBindings VansVKTileLightLists::GetReadBindings(std::uint32_t slot) const
    {
        const auto& frame = m_Frames[slot];
        return {
            { frame.header.GetNativeBuffer(), 0, frame.header.GetBufferSize() },
            { frame.indices.GetNativeBuffer(), 0, frame.indices.GetBufferSize() }
        };
    }

    void VansVKTileLightLists::Record(VansVKCommandBuffer& commands, std::uint32_t slot,
        VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, bool asyncCompute)
    {
        commands.EnsureComputeShader(*m_Shader, { globalLayout, m_Layout });
        const std::vector<VkDescriptorSet> sets{ globalSet, m_Sets.at(slot) };
        constexpr auto largestLightCapacity = std::max({ LIGHT_MAX_POINT_COUNT, LIGHT_MAX_SPOT_COUNT, LIGHT_MAX_RECT_COUNT });
        constexpr auto projectionGroups = (largestLightCapacity + TILE_LIGHT_PROJECTION_GROUP_SIZE - 1)
            / TILE_LIGHT_PROJECTION_GROUP_SIZE;
        const std::uint32_t projectLights = 1u;
        commands.DispatchCompute(*m_Shader, projectionGroups, 1, 1, sets, &projectLights, sizeof(projectLights));

        VkMemoryBarrier writeToRead{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        writeToRead.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        writeToRead.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { writeToRead });

        const std::uint32_t buildLists = 0u;
        commands.DispatchCompute(*m_Shader, (m_Grid.width + 7) / 8, (m_Grid.height + 7) / 8, 1, sets, &buildLists, sizeof(buildLists));
        // The compute queue's cross-queue fragment consumers wait on TileLightReady.
        commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | (asyncCompute ? 0u : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT), { writeToRead });
    }
}
