#include "VansVKTransmissionGlass.h"

#include "VansDescriptorSetLayouts.h"
#include "VansRenderPass.h"
#include "VansVKDescriptorManager.h"
#include <algorithm>

namespace VansGraphics
{
namespace
{
    constexpr auto Sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    constexpr auto DepthReadOnly = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    constexpr auto ColorReadOnly = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkDescriptorImageInfo Sample(VansVKImage& image, VkImageLayout layout)
    {
        return {image.GetSampler(), image.GetImageView(), layout};
    }
}

void VansVKTransmissionGlass::InitializeAtIdle(VansRenderPassManager& passes, VansVKImage* ssrReflection)
{
    ReleaseAtIdle();
    VansDescriptorSetLayoutFactory::CreateAndAllocate_TransmissionGlass(
        m_Layout, m_Sets, VansCommandRecordingConfig::MaximumFramesInFlight);
    BindSharedTargetsAtIdle(passes, ssrReflection);
}

void VansVKTransmissionGlass::BindSharedTargetsAtIdle(VansRenderPassManager& passes, VansVKImage* ssrReflection)
{
    const auto targetCount = passes.GetSceneColorSnapshotTargetCount();
    if (m_Sets.empty() || targetCount == 0)
        return;

    const auto depthCount = passes.GetGBufferFrameTargetCount();
    const auto generation = passes.GetGBufferFrameTargetGeneration();
    const VkDescriptorImageInfo cascade{passes.GetCascadeShadowSampler(), passes.GetCascadeShadowArrayView(), DepthReadOnly};
    const auto punctual = passes.GetPunctualShadowDescriptorInfos();
    const auto reflection = ssrReflection ? Sample(*ssrReflection, VK_IMAGE_LAYOUT_GENERAL) : VkDescriptorImageInfo{};

    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    descriptors.BeginDescriptorUpdate();
    for (std::uint32_t slot = 0; slot < m_Sets.size(); ++slot)
    {
        const auto target = std::min(slot, targetCount - 1u);
        auto& depth = passes.GetDepth(slot < depthCount ? slot : 0u);
        const auto background = Sample(passes.GetViewBackground(target), ColorReadOnly);
        const auto opaque = Sample(passes.GetRawSurfaceRadianceSnapshot(target), ColorReadOnly);
        const auto set = m_Sets[slot];
        descriptors.WriteImageDescriptor(set, SCENE_MEDIA_BINDING_VIEW_BACKGROUND, Sampled, {background});
        descriptors.WriteImageDescriptor(set, TRANSMISSION_GLASS_BINDING_OPAQUE_SCENE_COLOR, Sampled, {opaque});
        descriptors.WriteImageDescriptor(set, TRANSMISSION_GLASS_BINDING_SSR_REFLECTION, Sampled,
            {ssrReflection ? reflection : opaque});
        AppendOpaqueDepthBinding(descriptors, slot, Sample(depth, DepthReadOnly), generation);
        descriptors.WriteImageDescriptor(set, TRANSMISSION_GLASS_BINDING_CASCADE_SHADOW, Sampled, {cascade});
        descriptors.WriteImageDescriptor(set, TRANSMISSION_GLASS_BINDING_PUNCTUAL_SHADOW, Sampled, punctual);
    }
    descriptors.CommitDescriptorUpdates();
    m_Ready = true;
}

void VansVKTransmissionGlass::ReleaseAtIdle()
{
    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    descriptors.DestroyDescriptorSet(m_Sets);
    descriptors.ReleaseDescriptorSetLayout(m_Layout);
    m_OpaqueDepthBindings.fill({});
    m_Ready = false;
}

VansTransmissionGlassBinding VansVKTransmissionGlass::Binding(std::uint32_t slot) const
{
    return m_Ready && slot < m_Sets.size()
        ? VansTransmissionGlassBinding{m_Layout, m_Sets[slot]} : VansTransmissionGlassBinding{};
}

bool VansVKTransmissionGlass::NeedsOpaqueDepthBinding(std::uint32_t slot, VkImageView view, std::uint64_t generation) const
{
    const auto& bound = m_OpaqueDepthBindings[slot];
    return m_Ready && (bound.view != view || bound.generation != generation);
}

void VansVKTransmissionGlass::AppendOpaqueDepthBinding(VansVKDescriptorManager& descriptors, std::uint32_t slot,
    const VkDescriptorImageInfo& depth, std::uint64_t generation)
{
    descriptors.WriteImageDescriptor(m_Sets[slot], TRANSMISSION_GLASS_BINDING_OPAQUE_DEPTH, Sampled, {depth});
    m_OpaqueDepthBindings[slot] = {depth.imageView, generation};
}
}
