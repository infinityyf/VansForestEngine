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
    void VansVKTileLightLists::Initialize(VkDevice& device, VkExtent2D extent)
    {
        const auto gridX = (extent.width + TILE_LIGHT_TILE_SIZE - 1) / TILE_LIGHT_TILE_SIZE;
        const auto gridY = (extent.height + TILE_LIGHT_TILE_SIZE - 1) / TILE_LIGHT_TILE_SIZE;
        const auto totalTiles = gridX * gridY;
        m_GroupsX = (gridX + 7) / 8;
        m_GroupsY = (gridY + 7) / 8;

        const auto createStorage = [&](VansVKBuffer& buffer, VkDeviceSize bytes)
        {
            if (!buffer.CreatVulkanBuffer(device, bytes, VK_FORMAT_R32_SFLOAT,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
                throw std::runtime_error("TileLight storage buffer allocation failed");
        };

        // Each tile publishes the light counts and atlasless fallback selections.
        const auto headerBytes = totalTiles * TILE_LIGHT_HEADER_WORD_COUNT * sizeof(std::uint32_t);
        for (auto& frame : m_Frames)
            createStorage(frame.header, headerBytes);
        // One bit per uploaded light gives complete membership for every tile.
        const auto indexBytes = totalTiles * TILE_LIGHT_WORDS_PER_TILE * sizeof(std::uint32_t);
        for (auto& frame : m_Frames)
            createStorage(frame.indices, indexBytes);
        // Projection runs once per light before the tile dispatch.
        constexpr auto projectedBytes = (LIGHT_MAX_POINT_COUNT + LIGHT_MAX_SPOT_COUNT + LIGHT_MAX_RECT_COUNT)
            * TILE_LIGHT_PROJECTED_WORD_COUNT * sizeof(std::uint32_t);
        for (auto& frame : m_Frames)
            createStorage(frame.projectedLights, projectedBytes);

        const std::array<std::uint32_t, 4> params{ gridX, gridY, totalTiles, 0u };
        if (!m_Params.CreatVulkanBuffer(device, sizeof(params), VK_FORMAT_R32_SFLOAT,
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
            !m_Params.SetBufferData(params.data(), 0, sizeof(params)))
            throw std::runtime_error("TileLight params buffer initialization failed");

        m_Shader = VansShaderManager::Get().FindComputeShader("TileLightBuild");
        if (!m_Shader)
            throw std::runtime_error("TileLightBuild compute shader is missing");
        VansDescriptorSetLayoutFactory::CreateAndAllocate_TileLightBuild(
            m_Layout, m_Sets, VansCommandRecordingConfig::MaximumFramesInFlight);
        if (m_Sets.size() != m_Frames.size())
            throw std::runtime_error("TileLight frame descriptor allocation failed");

        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        for (std::uint32_t slot = 0; slot < m_Frames.size(); ++slot)
        {
            const auto& frame = m_Frames[slot];
            const auto read = GetReadBindings(slot);
            const auto set = m_Sets[slot];
            descriptors->WriteBufferDescriptor(set, TILE_BUILD_BINDING_GRID, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {read.header});
            descriptors->WriteBufferDescriptor(set, TILE_BUILD_BINDING_INDICES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {read.indices});
            descriptors->WriteBufferDescriptor(set, TILE_BUILD_BINDING_PROJECTED_LIGHTS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{ frame.projectedLights.GetNativeBuffer(), 0, frame.projectedLights.GetBufferSize() }});
            descriptors->WriteBufferDescriptor(set, TILE_BUILD_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                {{ m_Params.GetNativeBuffer(), 0, m_Params.GetBufferSize() }});
        }
        descriptors->CommitDescriptorUpdates();
    }

    void VansVKTileLightLists::ReleaseAtIdle(VkDevice& device)
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(m_Sets);
        descriptors->ReleaseDescriptorSetLayout(m_Layout);
        for (auto& frame : m_Frames)
        {
            frame.header.DestroyVulkanBuffer(device);
            frame.indices.DestroyVulkanBuffer(device);
            frame.projectedLights.DestroyVulkanBuffer(device);
        }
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
        const std::vector<VkDescriptorSet> sets{ globalSet, m_Sets[slot] };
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
        commands.DispatchCompute(*m_Shader, m_GroupsX, m_GroupsY, 1, sets, &buildLists, sizeof(buildLists));
        // The compute queue's cross-queue fragment consumers wait on TileLightReady.
        commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | (asyncCompute ? 0u : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT), { writeToRead });
    }
}
