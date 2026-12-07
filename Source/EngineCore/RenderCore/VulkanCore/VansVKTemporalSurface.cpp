#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKTemporalSurface.h"
#include "VansVKDescriptorManager.h"
#include "VansDescriptorSetLayouts.h"
#include "VansRenderGraphVulkanSync.h"
#include "VansFrameSubmitOrchestrator.h"
#include "../TransparencyCore/VansTransparencyGPU.h"
#include "../VansShaderManager.h"
#include <stdexcept>
#include <utility>

namespace VansGraphics
{
bool VansVKTemporalSurface::Matches(VkExtent2D extent, std::uint32_t slots) const
{
    return slots != 0u && slots == m_SlotCount &&
        extent.width == m_Extent.width && extent.height == m_Extent.height;
}

void VansVKTemporalSurface::DestroyImages(VkDevice& device, ImageSlots& images)
{
    for (auto& slot : images)
    {
        if (!slot) continue;
        for (auto* image : slot->All())
            image->DestroyVulkanImage(device);
        slot.reset();
    }
}

void VansVKTemporalSurface::ReleaseTargetsAtIdle(VkDevice& device)
{
    DestroyImages(device, m_Images);
    m_Extent = {};
    m_SlotCount = 0u;
    m_Published = false;
}

void VansVKTemporalSurface::ReleaseAtIdle(VkDevice& device)
{
    auto* descriptors = VansVKDescriptorManager::GetInstance();
    if (!m_Sets.empty()) descriptors->DestroyDescriptorSet(m_Sets);
    if (m_Layout) descriptors->ReleaseDescriptorSetLayout(m_Layout);
    m_Shader = nullptr;
    ReleaseTargetsAtIdle(device);
}

bool VansVKTemporalSurface::ConfigureAtIdle(VkDevice& device, VkExtent2D extent, std::uint32_t slots, std::string& error)
{
    if (!extent.width || !extent.height || !slots || slots > m_Images.size() || !device)
        return false;
    ImageSlots candidate;
    const auto create = [&](VansVKImage& image, VkFormat format)
    {
        return image.CreateVulkanImage(device, {extent.width, extent.height, 1u}, format, 1, 1, VK_IMAGE_TYPE_2D,
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            VK_SAMPLE_COUNT_1_BIT, false, false, true);
    };
    for (std::uint32_t slot = 0; slot < slots; ++slot)
    {
        auto& target = candidate[slot];
        target = std::make_unique<SlotImages>();
        if (!create(target->depth, VK_FORMAT_R32_SFLOAT) || !create(target->motion, VK_FORMAT_R16G16_SFLOAT) ||
            !create(target->coverage, VK_FORMAT_R16_SFLOAT) || !create(target->reactive, VK_FORMAT_R16_SFLOAT))
        {
            DestroyImages(device, candidate);
            return false;
        }
    }
    if (!PrepareProgramAndDescriptors(error))
    {
        DestroyImages(device, candidate);
        return false;
    }
    ReleaseTargetsAtIdle(device);
    m_Images = std::move(candidate);
    m_Extent = extent;
    m_SlotCount = slots;
    return true;
}

bool VansVKTemporalSurface::PrepareProgramAndDescriptors(std::string& error)
{
    if (m_Layout) return true;
    constexpr auto stage = VK_SHADER_STAGE_COMPUTE_BIT;
    const std::vector<VkDescriptorSetLayoutBinding> bindings{
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, stage, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, stage, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stage, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stage, nullptr},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stage, nullptr},
        {5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stage, nullptr}};
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets;
    if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings, layout, sets,
        VansCommandRecordingConfig::MaximumFramesInFlight))
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        if (!sets.empty()) descriptors->DestroyDescriptorSet(sets);
        if (layout) descriptors->ReleaseDescriptorSetLayout(layout);
        error = "Cannot allocate temporal surface output descriptors";
        return false;
    }
    m_Layout = layout;
    m_Sets = std::move(sets);
    m_Shader = VansShaderManager::Get().FindComputeShader("TransparencyTemporalOutput");
    return true;
}

void VansVKTemporalSurface::InitializeFrame(VansVKCommandBuffer& command, std::uint32_t slot,
    VansVKImage& opaqueDepth, VansVKImage& opaqueMotion, VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet)
{
    const auto images = Images(slot).All();
    for (auto* image : images)
    {
        const bool fresh = image->GetImageLayout() == VK_IMAGE_LAYOUT_UNDEFINED;
        // The full overwrite also discards any recorded frame that was never submitted.
        VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command, *image,
            fresh ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, fresh ? 0u : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
            VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    }
    for (auto* input : {&opaqueDepth, &opaqueMotion})
    {
        const auto layout = input == &opaqueDepth
            ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command, *input, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT, layout, layout);
    }
    auto* descriptors = VansVKDescriptorManager::GetInstance();
    descriptors->BeginDescriptorUpdate();
    const auto set = m_Sets.at(slot);
    descriptors->WriteImageDescriptor(set, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{opaqueDepth.GetSampler(), opaqueDepth.GetImageView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}});
    descriptors->WriteImageDescriptor(set, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{opaqueMotion.GetSampler(), opaqueMotion.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    for (std::uint32_t i = 0; i < images.size(); ++i)
        descriptors->WriteImageDescriptor(set, i + 2u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            {{VK_NULL_HANDLE, images[i]->GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
    descriptors->CommitDescriptorUpdates();
    const VansTransparencyResolveParamsGPU output{0u, 0u, m_Extent.width, m_Extent.height, 0u, 0u, 0u,
        VANS_TRANSPARENCY_OUTPUT_TEMPORAL_INITIALIZE};
    Dispatch(command, slot, globalLayout, globalSet, output);
}

void VansVKTemporalSurface::RecordWindow(VansVKCommandBuffer& command, std::uint32_t slot,
    VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, const VansTransparencyResolveParamsGPU& region)
{
    auto output = region;
    output.compositionMode = VANS_TRANSPARENCY_OUTPUT_TEMPORAL_PUBLISH;
    Dispatch(command, slot, globalLayout, globalSet, output);
}

void VansVKTemporalSurface::Dispatch(VansVKCommandBuffer& command, std::uint32_t slot,
    VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, const VansTransparencyResolveParamsGPU& output)
{
    if (!m_Shader) throw std::runtime_error("Missing temporal surface output program");
    command.EnsureComputeShader(*m_Shader, {globalLayout, m_Layout});
    command.DispatchCompute(*m_Shader, (output.width + 7u) / 8u, (output.height + 7u) / 8u, 1u,
        {globalSet, m_Sets.at(slot)}, &output, sizeof(output));

    VkMemoryBarrier visible{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    visible.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    visible.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {visible});
}

void VansVKTemporalSurface::CompleteFrame(VansVKCommandBuffer& command, std::uint32_t slot)
{
    for (auto* image : Images(slot).All())
        VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command, *image, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    m_Published = true;
}

void VansVKTemporalSurface::AppendFrameResources(VansFrameSubmitNode& node, std::uint32_t slot) const
{
    if (!m_Published) return;
    const auto images = Images(slot).All();
    constexpr const char* names[]{"TemporalSurfaceDepth", "TemporalSurfaceMotion", "TemporalSurfaceCoverage", "TemporalSurfaceReactive"};
    for (std::size_t i = 0; i < images.size(); ++i)
        node.resources.push_back({names[i], VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            true, true, false, false, VansPhysicalResourceIdentity::ForImage(images[i]->GetImage())});
}

}
