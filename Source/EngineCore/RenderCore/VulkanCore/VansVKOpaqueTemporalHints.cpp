#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKOpaqueTemporalHints.h"
#include "VansDescriptorSetLayouts.h"
#include "VansVKCommandBuffer.h"
#include "VansVKDescriptorManager.h"
#include "VansVKImage.h"
#include "VansRenderGraphVulkanSync.h"
#include "../VansRenderRuntimeConfig.h"
#include "../VansShaderManager.h"

#include <stdexcept>

namespace VansGraphics
{
void VansVKOpaqueTemporalHints::BindPrograms()
{
    const auto& shaders = VansShaderManager::Get();
    m_Resolve = shaders.FindComputeShader("ResolveOpaqueTemporalHints");
    m_Compose = shaders.FindComputeShader("ComposeOpaqueTemporalHints");
}

void VansVKOpaqueTemporalHints::Clear(VansVKCommandBuffer& commands, VansVKImage& hints, std::uint64_t frame)
{
    const auto previous = hints.GetImageLayout();
    const bool fresh = previous == VK_IMAGE_LAYOUT_UNDEFINED;
    VansRenderGraphVulkanSyncRecorder::RecordImageTransition(commands, hints,
        fresh ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        fresh ? 0u : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
        previous, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const VkClearColorValue zero{};
    commands.ClearColorImage(hints, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, zero);
    VansRenderGraphVulkanSyncRecorder::RecordImageTransition(commands, hints, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
    m_ClearedFrame = frame;
}

void VansVKOpaqueTemporalHints::Resolve(VansVKCommandBuffer& commands, const ResolveInputs& images,
    VkExtent2D extent, std::uint32_t slot, std::uint64_t frame)
{
    if (m_ResolvedFrame == frame)
        return;
    if (m_ClearedFrame != frame)
        throw std::runtime_error("Opaque temporal hints were not produced by this frame.");

    if (!m_Layout)
    {
        const auto stage = VK_SHADER_STAGE_COMPUTE_BIT;
        const std::vector<VkDescriptorSetLayoutBinding> bindings{
            {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stage, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stage, nullptr},
            {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, stage, nullptr}};
        if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings, m_Layout, m_Sets,
            VansCommandRecordingConfig::MaximumFramesInFlight))
        {
            auto& descriptors = *VansVKDescriptorManager::GetInstance();
            descriptors.DestroyDescriptorSet(m_Sets);
            descriptors.ReleaseDescriptorSetLayout(m_Layout);
            throw std::runtime_error("Cannot allocate opaque temporal descriptors.");
        }
    }

    auto& hints = images.hints;
    auto& reactive = images.reactive;
    VansRenderGraphVulkanSyncRecorder::RecordImageTransition(commands, hints,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
        VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
    const auto previous = reactive.GetImageLayout();
    const bool fresh = previous == VK_IMAGE_LAYOUT_UNDEFINED;
    VansRenderGraphVulkanSyncRecorder::RecordImageTransition(commands, reactive,
        fresh ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        fresh ? 0u : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_SHADER_WRITE_BIT,
        previous, VK_IMAGE_LAYOUT_GENERAL);

    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    const auto set = m_Sets.at(slot);
    descriptors.BeginDescriptorUpdate();
    descriptors.WriteImageDescriptor(set, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        {{VK_NULL_HANDLE, hints.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
    descriptors.WriteImageDescriptor(set, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        {{VK_NULL_HANDLE, reactive.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
    if (auto* source = images.transparentReactive)
        descriptors.WriteImageDescriptor(set, 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{source->GetSampler(), source->GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    descriptors.CommitDescriptorUpdates();

    auto* shader = images.transparentReactive ? m_Compose : m_Resolve;
    if (!shader)
        throw std::runtime_error("Opaque temporal resolver is unavailable.");
    const std::uint32_t dimensions[]{extent.width, extent.height};
    commands.EnsureComputeShader(*shader, {m_Layout});
    commands.DispatchCompute(*shader, (extent.width + 7u) / 8u, (extent.height + 7u) / 8u, 1u,
        {set}, dimensions, sizeof(dimensions));

    // GENERAL also satisfies FidelityFX GENERIC_READ, which includes COPY_SRC.
    VansRenderGraphVulkanSyncRecorder::RecordImageTransition(commands, reactive, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
        VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
    m_ResolvedFrame = frame;
}

void VansVKOpaqueTemporalHints::ReleaseAtIdle()
{
    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    if (!m_Sets.empty())
        descriptors.DestroyDescriptorSet(m_Sets);
    if (m_Layout)
        descriptors.ReleaseDescriptorSetLayout(m_Layout);
    m_Resolve = nullptr;
    m_Compose = nullptr;
    m_ClearedFrame = m_ResolvedFrame = ~std::uint64_t{0};
}
}
