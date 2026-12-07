#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKFSRCompositionMasks.h"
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
bool VansVKFSRCompositionMasks::Program::AllocateDescriptors(const std::vector<VkDescriptorSetLayoutBinding>& bindings)
{
    if (VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings, layout, sets,
        VansCommandRecordingConfig::MaximumFramesInFlight))
        return true;
    ReleaseDescriptors();
    return false;
}

void VansVKFSRCompositionMasks::Program::ReleaseDescriptors()
{
    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    if (!sets.empty())
        descriptors.DestroyDescriptorSet(sets);
    if (layout)
        descriptors.ReleaseDescriptorSetLayout(layout);
}

void VansVKFSRCompositionMasks::BindPrograms()
{
    const auto& shaders = VansShaderManager::Get();
    m_Transparent.shader = shaders.FindComputeShader("TemporalCompositionMasks");
    m_Opaque.shader = shaders.FindComputeShader("MergeOpaqueFSRMask");
}

void VansVKFSRCompositionMasks::RecordTransparent(VansVKCommandBuffer& commands, std::uint32_t slot,
    VkExtent2D extent, const TransparentInputs& images)
{
    auto& program = m_Transparent;
    if (!program.shader)
        throw std::runtime_error("Missing temporal composition mask consumer program");
    if (!program.layout)
    {
        const auto stage = VK_SHADER_STAGE_COMPUTE_BIT;
        const std::vector<VkDescriptorSetLayoutBinding> bindings{
            {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stage, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stage, nullptr},
            {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, stage, nullptr},
            {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, stage, nullptr}};
        if (!program.AllocateDescriptors(bindings))
            throw std::runtime_error("Cannot allocate temporal mask consumer descriptors");
    }

    for (auto* image : {&images.reactive, &images.composition})
    {
        const auto previous = image->GetImageLayout();
        const bool fresh = previous == VK_IMAGE_LAYOUT_UNDEFINED;
        const bool preserve = image == &images.reactive;
        VansRenderGraphVulkanSyncRecorder::RecordImageTransition(commands, *image,
            fresh ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            fresh ? 0u : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            preserve ? previous : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
        // The reactive mask includes the SDK's auto-reactive pixels. Composition is fully overwritten.
    }

    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    const auto set = program.sets.at(slot);
    descriptors.BeginDescriptorUpdate();
    descriptors.WriteImageDescriptor(set, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        {{VK_NULL_HANDLE, images.reactive.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
    descriptors.WriteImageDescriptor(set, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        {{VK_NULL_HANDLE, images.composition.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
    descriptors.WriteImageDescriptor(set, 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{images.coverage.GetSampler(), images.coverage.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    descriptors.WriteImageDescriptor(set, 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{images.opaqueReactive.GetSampler(), images.opaqueReactive.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
    descriptors.CommitDescriptorUpdates();

    const std::uint32_t dimensions[]{extent.width, extent.height};
    commands.EnsureComputeShader(*program.shader, {program.layout});
    commands.DispatchCompute(*program.shader, (extent.width + 7u) / 8u, (extent.height + 7u) / 8u, 1u,
        {set}, dimensions, sizeof(dimensions));

    for (auto* image : {&images.reactive, &images.composition})
        VansRenderGraphVulkanSyncRecorder::RecordImageTransition(commands, *image, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            // FidelityFX GENERIC_READ includes COPY_SRC and expects GENERAL.
            VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
}

void VansVKFSRCompositionMasks::RecordOpaqueReactive(VansVKCommandBuffer& commands, std::uint32_t slot,
    VkExtent2D extent, VansVKImage& reactive, VansVKImage& opaqueReactive)
{
    auto& program = m_Opaque;
    if (!program.shader)
        throw std::runtime_error("Opaque FSR mask merger is unavailable.");
    if (!program.layout)
    {
        const auto stage = VK_SHADER_STAGE_COMPUTE_BIT;
        const std::vector<VkDescriptorSetLayoutBinding> bindings{
            {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stage, nullptr},
            {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, stage, nullptr}};
        if (!program.AllocateDescriptors(bindings))
            throw std::runtime_error("Cannot allocate opaque FSR mask descriptors.");
    }

    VansRenderGraphVulkanSyncRecorder::RecordImageTransition(commands, reactive, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, reactive.GetImageLayout(), VK_IMAGE_LAYOUT_GENERAL);

    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    const auto set = program.sets.at(slot);
    descriptors.BeginDescriptorUpdate();
    descriptors.WriteImageDescriptor(set, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        {{VK_NULL_HANDLE, reactive.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
    descriptors.WriteImageDescriptor(set, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{opaqueReactive.GetSampler(), opaqueReactive.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
    descriptors.CommitDescriptorUpdates();

    const std::uint32_t dimensions[]{extent.width, extent.height};
    commands.EnsureComputeShader(*program.shader, {program.layout});
    commands.DispatchCompute(*program.shader, (extent.width + 7u) / 8u, (extent.height + 7u) / 8u, 1u,
        {set}, dimensions, sizeof(dimensions));
    VansRenderGraphVulkanSyncRecorder::RecordImageTransition(commands, reactive, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
        VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
}

void VansVKFSRCompositionMasks::ReleaseTransparentDescriptorsAtIdle()
{
    m_Transparent.ReleaseDescriptors();
}

void VansVKFSRCompositionMasks::ReleaseAtIdle()
{
    for (auto* program : {&m_Transparent, &m_Opaque})
    {
        program->ReleaseDescriptors();
        program->shader = nullptr;
    }
}
}
