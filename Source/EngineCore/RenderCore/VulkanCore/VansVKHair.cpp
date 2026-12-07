#include "VansVKHair.h"

#include "VansDescriptorSetLayouts.h"
#include "VansFrameSubmitOrchestrator.h"
#include "VansRenderPass.h"
#include "VansTexture.h"
#include "VansVKAmbientSkyCache.h"
#include "VansVKDescriptorManager.h"
#include "../BRDFData/VansIESProfile.h"
#include "../RayTracingCore/VansRayTracing.h"
#include "../TransparencyCore/VansTransparencyGPU.h"
#include "../VansScene.h"
#include "../VansShaderManager.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include <algorithm>
#include <stdexcept>

namespace VansGraphics
{
namespace
{
    constexpr auto FrameSlots = VansCommandRecordingConfig::MaximumFramesInFlight;
    constexpr auto Sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    constexpr auto StorageImage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    constexpr auto StorageBuffer = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    constexpr auto DepthReadOnly = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

    VkDescriptorImageInfo Sample(VansVKImage& image, VkImageLayout layout)
    {
        return {image.GetSampler(), image.GetImageView(), layout};
    }

    VkDescriptorBufferInfo BufferInfo(const VansVKBuffer& buffer)
    {
        return {buffer.GetNativeBuffer(), 0, buffer.GetBufferSize()};
    }

    void WriteDebugTargetBindings(VansVKDescriptorManager& descriptors, VkDescriptorSet set,
        const VkDescriptorBufferInfo& depths, const VkDescriptorImageInfo& color, const VkDescriptorImageInfo& opticalDepth)
    {
        descriptors.WriteImageDescriptor(set, 0, StorageImage, {opticalDepth});
        descriptors.WriteBufferDescriptor(set, 1, StorageBuffer, {depths});
        descriptors.WriteImageDescriptor(set, 2, Sampled, {color});
    }

    void WriteCompositeTargetBindings(VansVKDescriptorManager& descriptors, VkDescriptorSet set,
        const VkDescriptorImageInfo& color, const VkDescriptorImageInfo& opticalDepth)
    {
        descriptors.WriteImageDescriptor(set, HAIR_COMP_BINDING_COLOR, Sampled, {color});
        descriptors.WriteImageDescriptor(set, HAIR_COMP_BINDING_OPTICAL_DEPTH, StorageImage, {opticalDepth});
    }
}

void VansVKHair::Initialize(VkDevice device)
{
    m_Device = device;
    auto& programs = VansShaderManager::Get();
    m_DepthResolve = programs.FindGraphicsShader("HairDepthResolve");
    m_PackedDepthResolve = programs.FindGraphicsShader("HairPackedDepthResolve");
    m_PackedLightingSeed = programs.FindGraphicsShader("HairPackedLightingSeed");
    m_CompositeShader = programs.FindGraphicsShader("HairComposite");
    m_DebugShader = programs.FindComputeShader("HairDebug");
}

void VansVKHair::ShutdownAtIdle()
{
    if (m_Device == VK_NULL_HANDLE)
        return;
    ReleaseTargetsAtIdle();
    m_DepthResolve = nullptr;
    m_PackedDepthResolve = nullptr;
    m_PackedLightingSeed = nullptr;
    m_CompositeShader = nullptr;
    m_DebugShader = nullptr;
    m_Device = VK_NULL_HANDLE;
}

void VansVKHair::ReleaseTargetsAtIdle()
{
    ReleaseLightingAtIdle();
    ReleaseCompositeAtIdle();
}

void VansVKHair::ReleaseLightingAtIdle()
{
    if (m_Device == VK_NULL_HANDLE)
        return;
    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    m_DebugReady.store(false, std::memory_order_release);
    m_DebugRequested.store(false, std::memory_order_release);
    descriptors.DestroyDescriptorSet(m_DebugSets);
    descriptors.ReleaseDescriptorSetLayout(m_DebugLayout);
    m_DebugImage.DestroyVulkanImage(m_Device);
    descriptors.DestroyDescriptorSet(m_LightingSets);
    descriptors.ReleaseDescriptorSetLayout(m_LightingLayout);
    m_LightingReady = false;
    m_UsesGI = false;
    m_DepthViews.fill(VK_NULL_HANDLE);
    m_DepthGenerations.fill(0);
}

void VansVKHair::ReleaseCompositeAtIdle()
{
    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    descriptors.DestroyDescriptorSet(m_CompositeSets);
    descriptors.ReleaseDescriptorSetLayout(m_CompositeLayout);
}

void VansVKHair::PrepareLightingAtIdle(VansRenderPassManager& passes, VansIESProfileManager& ies,
    VansTexture* sky, const VansRayTracing& gi, const VansVKAmbientSkyCache& ambient)
{
    ReleaseLightingAtIdle();
    const auto targetCount = passes.GetHairFrameTargetCount();
    if (!ies.IsGPUResourcesCreated() || !targetCount ||
        passes.GetHairOpticalDepth(0).GetImage() == VK_NULL_HANDLE)
        return;
    VansDescriptorSetLayoutFactory::CreateAndAllocate_HairLighting(m_LightingLayout, m_LightingSets, FrameSlots);
    if (m_LightingSets.empty())
        return;

    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    const auto gbufferCount = passes.GetGBufferFrameTargetCount();
    const auto generation = passes.GetGBufferFrameTargetGeneration();
    const auto punctual = passes.GetPunctualShadowDescriptorInfos();
    const VkDescriptorImageInfo cascade{passes.GetCascadeShadowSampler(), passes.GetCascadeShadowArrayView(), DepthReadOnly};
    const VkDescriptorImageInfo iesProfile{ies.GetIESProfileTexture().GetSampler(),
        ies.GetIESProfileArrayView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    for (std::uint32_t slot = 0; slot < FrameSlots; ++slot)
    {
        const auto layerSlot = slot < targetCount ? slot : 0u;
        auto& depth = passes.GetDepth(slot < gbufferCount ? slot : 0u);
        descriptors.BeginDescriptorUpdate();
        descriptors.WriteBufferDescriptor(m_LightingSets[slot], HAIR_LIGHTING_BINDING_LAYER_DEPTHS, StorageBuffer,
            {BufferInfo(passes.GetHairLayerDepthBuffer(layerSlot))});
        descriptors.WriteImageDescriptor(m_LightingSets[slot], HAIR_LIGHTING_BINDING_PUNCTUAL_SHADOW, Sampled, punctual);
        descriptors.WriteImageDescriptor(m_LightingSets[slot], HAIR_LIGHTING_BINDING_CASCADE_SHADOW, Sampled, {cascade});
        descriptors.WriteImageDescriptor(m_LightingSets[slot], HAIR_LIGHTING_BINDING_IES, Sampled, {iesProfile});
        AppendOpaqueDepthBinding(descriptors, slot, Sample(depth, DepthReadOnly), generation);
        descriptors.CommitDescriptorUpdates();
    }
    RefreshLightingAtIdle(sky, gi, ambient);
}

void VansVKHair::RefreshLightingAtIdle(VansTexture* sky, const VansRayTracing& gi, const VansVKAmbientSkyCache& ambient)
{
    m_LightingReady = false;
    if (m_LightingSets.empty())
        return;
    const auto [skyX, skyY, skyZ] = ambient.GetImages();
    const auto& layout = gi.GetGIProbeLayoutBuffer();
    const auto regionCount = gi.GetGIRegionCount();
    if (!sky || !skyX || !skyY || !skyZ || (regionCount && layout.GetNativeBuffer() == VK_NULL_HANDLE))
        return;
    for (std::uint32_t slot = 0; slot < FrameSlots; ++slot)
        if (ambient.InfoBuffer(slot).GetNativeBuffer() == VK_NULL_HANDLE)
            return;
    if (regionCount > kGIMaximumRegionCount)
        throw std::runtime_error("Hair GI region count exceeds the shared descriptor contract");

    std::vector<VkDescriptorImageInfo> irradiance, visibility;
    std::vector<VkDescriptorBufferInfo> states;
    for (std::uint32_t region = 0; region < regionCount; ++region)
    {
        auto* light = gi.GetGIRegionIrradianceAtlas(region);
        auto* depth = gi.GetGIRegionVisibilityAtlas(region);
        const auto* state = gi.GetGIRegionProbeStateBuffer(region);
        if (!light || !depth || !state || state->GetNativeBuffer() == VK_NULL_HANDLE)
            throw std::runtime_error("Hair GI region resources are incomplete");
        irradiance.push_back(Sample(light->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
        visibility.push_back(Sample(depth->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
        states.push_back(BufferInfo(*state));
    }
    if (regionCount)
    {
        // Shader indexing uses the actual region count. The remainder of each array stays valid.
        irradiance.resize(kGIMaximumRegionCount, irradiance.front());
        visibility.resize(kGIMaximumRegionCount, visibility.front());
        states.resize(kGIMaximumRegionCount, states.front());
    }

    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    for (std::uint32_t slot = 0; slot < FrameSlots; ++slot)
    {
        const VkDescriptorSet set = m_LightingSets[slot];
        descriptors.BeginDescriptorUpdate();
        if (regionCount)
        {
            descriptors.WriteImageDescriptor(set, HAIR_LIGHTING_BINDING_GI_IRRADIANCE, Sampled, irradiance);
            descriptors.WriteImageDescriptor(set, HAIR_LIGHTING_BINDING_GI_VISIBILITY, Sampled, visibility);
            descriptors.WriteBufferDescriptor(set, HAIR_LIGHTING_BINDING_GI_STATE, StorageBuffer, states);
            descriptors.WriteBufferDescriptor(set, HAIR_LIGHTING_BINDING_GI_LAYOUT, StorageBuffer,
                {BufferInfo(layout),BufferInfo(gi.GetGIProbeTopologyBuffer())});
        }
        descriptors.WriteImageDescriptor(set, HAIR_LIGHTING_BINDING_SKY_DIFFUSE, Sampled,
            {Sample(sky->GetImage(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)});
        descriptors.WriteImageDescriptor(set, DEFERRED_BINDING_AMBIENT_SKY_CACHE_X, Sampled, {Sample(*skyX, VK_IMAGE_LAYOUT_GENERAL)});
        descriptors.WriteImageDescriptor(set, DEFERRED_BINDING_AMBIENT_SKY_CACHE_Y, Sampled, {Sample(*skyY, VK_IMAGE_LAYOUT_GENERAL)});
        descriptors.WriteImageDescriptor(set, DEFERRED_BINDING_AMBIENT_SKY_CACHE_Z, Sampled, {Sample(*skyZ, VK_IMAGE_LAYOUT_GENERAL)});
        descriptors.WriteBufferDescriptor(set, DEFERRED_BINDING_AMBIENT_SKY_CACHE_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            {BufferInfo(ambient.InfoBuffer(slot))});
        descriptors.CommitDescriptorUpdates();
    }
    m_UsesGI = regionCount != 0;
    m_LightingReady = true;
}

void VansVKHair::PrepareCompositeAtIdle(VansRenderPassManager& passes)
{
    ReleaseCompositeAtIdle();
    const auto targetCount = passes.GetHairFrameTargetCount();
    if (!targetCount)
        return;
    VansDescriptorSetLayoutFactory::CreateAndAllocate_HairComposite(m_CompositeLayout, m_CompositeSets, FrameSlots);
    if (m_CompositeSets.empty())
        return;
    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    descriptors.BeginDescriptorUpdate();
    for (std::uint32_t slot = 0; slot < FrameSlots; ++slot)
    {
        const auto target = slot < targetCount ? slot : 0u;
        WriteCompositeTargetBindings(descriptors, m_CompositeSets[slot],
            Sample(passes.GetHairColor(target), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL),
            {VK_NULL_HANDLE, passes.GetHairOpticalDepth(target).GetImageView(), VK_IMAGE_LAYOUT_GENERAL});
    }
    descriptors.CommitDescriptorUpdates();
}

void VansVKHair::RebindFrameTargetsAtIdle(VansRenderPassManager& passes)
{
    const auto targetCount = passes.GetHairFrameTargetCount();
    if (!targetCount)
        return;
    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    descriptors.BeginDescriptorUpdate();
    for (std::uint32_t slot = 0; slot < FrameSlots; ++slot)
    {
        const auto target = slot < targetCount ? slot : 0u;
        const auto depths = BufferInfo(passes.GetHairLayerDepthBuffer(target));
        const auto color = Sample(passes.GetHairColor(target), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        const VkDescriptorImageInfo opticalDepth{VK_NULL_HANDLE, passes.GetHairOpticalDepth(target).GetImageView(),
            VK_IMAGE_LAYOUT_GENERAL};
        if (!m_LightingSets.empty())
            descriptors.WriteBufferDescriptor(m_LightingSets[slot], HAIR_LIGHTING_BINDING_LAYER_DEPTHS, StorageBuffer, {depths});
        if (!m_CompositeSets.empty())
            WriteCompositeTargetBindings(descriptors, m_CompositeSets[slot], color, opticalDepth);
        if (!m_DebugSets.empty())
            WriteDebugTargetBindings(descriptors, m_DebugSets[slot], depths, color, opticalDepth);
    }
    descriptors.CommitDescriptorUpdates();
}

bool VansVKHair::NeedsOpaqueDepthBinding(std::uint32_t slot, VkImageView view, std::uint64_t generation) const
{
    return !m_LightingSets.empty() && (m_DepthViews[slot] != view || m_DepthGenerations[slot] != generation);
}

void VansVKHair::AppendOpaqueDepthBinding(VansVKDescriptorManager& descriptors, std::uint32_t slot,
    const VkDescriptorImageInfo& depth, std::uint64_t generation)
{
    descriptors.WriteImageDescriptor(m_LightingSets[slot], HAIR_LIGHTING_BINDING_OPAQUE_DEPTH, Sampled, {depth});
    m_DepthViews[slot] = depth.imageView;
    m_DepthGenerations[slot] = generation;
}

VansHairLightingBinding VansVKHair::LightingBinding(std::uint32_t slot) const
{
    return m_LightingSets.empty() ? VansHairLightingBinding{} : VansHairLightingBinding{m_LightingLayout, m_LightingSets[slot], m_UsesGI};
}

VansHairLightingBinding VansVKHair::LightingBindingForCapture(std::uint32_t slot) const
{
    return m_LightingReady ? LightingBinding(slot) : VansHairLightingBinding{};
}

void VansVKHair::RecordVisibility(const VansHairRenderFrame& frame)
{
    const auto depths = BufferInfo(frame.passes.GetHairLayerDepthBuffer(frame.slot));
    VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer = depths.buffer;
    barrier.size = depths.range;
    constexpr auto shaderStages = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    frame.command.PipelineBarrier(shaderStages, VK_PIPELINE_STAGE_TRANSFER_BIT, {}, {barrier}, {});
    frame.command.FillBuffer(depths.buffer, 0, depths.range, 0xffffffffu);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    frame.command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, shaderStages, {}, {barrier}, {});

    {
        VANS_GPU_SCOPE(frame.command.GetVKCommandBuffer(), "Hair Visibility Pass");
        frame.passes.BeginRenderPass(frame.passes.GetVansHairVisibilityPass(), frame.command, frame.state, frame.slot);
        frame.scene.DrawHairNodes(m_Device, frame.command, frame.state, VansPass::HAIR_VISIBILITY, LightingBinding(frame.slot));
        frame.passes.EndRenderPass(frame.command, frame.state);
    }

    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    frame.command.PipelineBarrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, shaderStages, {}, {barrier}, {});
}

void VansVKHair::RecordDepthResolve(const VansHairRenderFrame& frame, const VansTransparencyResolveParamsGPU* packedRegion)
{
    VANS_GPU_SCOPE(frame.command.GetVKCommandBuffer(), "Hair Depth Resolve Pass");
    frame.passes.BeginRenderPass(frame.passes.GetVansHairDepthResolvePass(), frame.command, frame.state, frame.slot);
    RecordFullscreen(frame, packedRegion ? m_PackedDepthResolve : m_DepthResolve, packedRegion);
    frame.passes.EndRenderPass(frame.command, frame.state);
}

void VansVKHair::RecordBaseLighting(const VansHairRenderFrame& frame, bool hasMedia, VkCommandBuffer timingCommand)
{
    VANS_GPU_SCOPE(timingCommand, "HairLighting.BasePass");
    frame.passes.BeginRenderPass(frame.passes.GetVansHairLightingPass(), frame.command, frame.state, frame.slot);
    if (!hasMedia)
        RecordLightingDraws(frame, false);
    frame.passes.EndRenderPass(frame.command, frame.state);
}

void VansVKHair::RecordMediaLighting(const VansHairRenderFrame& frame, const VansTransparencyResolveParamsGPU& region,
    bool packed, VkCommandBuffer timingCommand)
{
    {
        VANS_GPU_SCOPE(timingCommand, "HairLighting.MediaDraw");
        frame.passes.BeginRenderPass(frame.passes.GetVansHairLightingLoadPass(), frame.command, frame.state, frame.slot);
        frame.command.SetScissor(0u, {{{static_cast<std::int32_t>(region.x), static_cast<std::int32_t>(region.y)},
            {region.width, region.height}}});
        if (packed)
        {
            VANS_GPU_SCOPE(timingCommand, "HairLighting.PackedSeed");
            RecordFullscreen(frame, m_PackedLightingSeed, &region);
        }
        RecordLightingDraws(frame, true);
        frame.passes.EndRenderPass(frame.command, frame.state);
    }
    // Transparency resolve consumes the query state written by the media draw.
    VkMemoryBarrier queryReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    queryReady.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    queryReady.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    constexpr auto shaderStages = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    frame.command.PipelineBarrier(shaderStages, shaderStages, {queryReady});
}

void VansVKHair::RecordLightingDraws(const VansHairRenderFrame& frame, bool hasMedia)
{
    if (!m_LightingReady)
        return;
    const auto* pass = hasMedia
        ? (m_UsesGI ? VansPass::HAIR_LIGHTING_MEDIA : VansPass::HAIR_LIGHTING_MEDIA_SKY)
        : (m_UsesGI ? VansPass::HAIR_LIGHTING : VansPass::HAIR_LIGHTING_SKY);
    frame.scene.DrawHairNodes(m_Device, frame.command, frame.state, pass, LightingBinding(frame.slot));
}

void VansVKHair::RecordFullscreen(const VansHairRenderFrame& frame, VansGraphicsShader* shader,
    const VansTransparencyResolveParamsGPU* region)
{
    if (!m_LightingReady)
        return;
    if (!shader)
        throw std::runtime_error("Hair fullscreen shader is not registered");
    frame.state.vertexInputBindingDescriptions = nullptr;
    frame.state.vertexInputAttributeDescriptions = nullptr;
    auto* pipeline = frame.command.EnsureGraphicsShader(*shader, frame.state,
        {frame.scene.GetGlobalDescriptorSetLayout(), m_LightingLayout});
    if (!pipeline)
        throw std::runtime_error(shader->GetPipelineProgramDesc().name + " pipeline is unavailable");
    frame.command.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *shader, 0,
        {frame.scene.GetGlobalDescriptorSet(), m_LightingSets[frame.slot]}, {});
    frame.command.BindGraphicsPipeline(*pipeline);
    if (region)
        frame.command.UpdatePushConstants(*pipeline, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            0u, sizeof(*region), region);
    frame.command.Draw(3, 1, 0, 0);
}

void VansVKHair::RecordComposite(const VansHairRenderFrame& frame)
{
    if (!m_CompositeShader || m_CompositeSets.empty())
        return;
    auto& shader = *m_CompositeShader;
    frame.state.vertexInputBindingDescriptions = nullptr;
    frame.state.vertexInputAttributeDescriptions = nullptr;
    const std::vector<VkDescriptorSetLayout> layouts{frame.scene.GetGlobalDescriptorSetLayout(), m_CompositeLayout};
    const std::vector<VkDescriptorSet> sets{frame.scene.GetGlobalDescriptorSet(), m_CompositeSets[frame.slot]};
    auto* pipeline = frame.command.EnsureGraphicsShader(shader, frame.state, layouts);
    if (!pipeline)
        return;
    frame.command.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, shader, 0, sets, {});
    frame.command.BindGraphicsPipeline(*pipeline);
    frame.command.Draw(3, 1, 0, 0);
}

bool VansVKHair::RecordDebugPreview(const VansHairRenderFrame& frame)
{
    if (!m_DebugRequested.exchange(false, std::memory_order_acq_rel) || !m_DebugShader)
        return false;
    if (m_DebugImage.GetImage() == VK_NULL_HANDLE)
    {
        const auto extent = frame.passes.GetHairColor(frame.slot).GetImageDimension();
        const auto longestSide = (std::max)(extent.width, extent.height);
        if (!longestSide)
            return false;
        const auto previewSide = (std::min)(longestSide, 960u);
        const auto width = (std::max)(1u, extent.width * previewSide / longestSide);
        const auto height = (std::max)(1u, extent.height * previewSide / longestSide);
        auto& descriptors = *VansVKDescriptorManager::GetInstance();
        if (!m_DebugImage.CreateVulkanImage(m_Device, {width, height, 1}, VK_FORMAT_R8G8B8A8_UNORM,
                1, 8, VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_SAMPLE_COUNT_1_BIT, false, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE) ||
            !VansDescriptorSetLayoutFactory::CreateAndAllocate_HairDebug(m_DebugLayout, m_DebugSets, FrameSlots))
        {
            descriptors.DestroyDescriptorSet(m_DebugSets);
            descriptors.ReleaseDescriptorSetLayout(m_DebugLayout);
            m_DebugImage.DestroyVulkanImage(m_Device);
            VANS_LOG_ERROR("[HairDebug] Could not allocate intermediate preview resources");
            return false;
        }

        const auto targetCount = frame.passes.GetHairFrameTargetCount();
        const VkDescriptorImageInfo preview{VK_NULL_HANDLE, m_DebugImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL};
        descriptors.BeginDescriptorUpdate();
        for (std::uint32_t slot = 0; slot < FrameSlots; ++slot)
        {
            const auto target = slot < targetCount ? slot : 0u;
            WriteDebugTargetBindings(descriptors, m_DebugSets[slot],
                BufferInfo(frame.passes.GetHairLayerDepthBuffer(target)),
                Sample(frame.passes.GetHairColor(target), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL),
                {VK_NULL_HANDLE, frame.passes.GetHairOpticalDepth(target).GetImageView(), VK_IMAGE_LAYOUT_GENERAL});
            descriptors.WriteImageDescriptor(m_DebugSets[slot], 3, StorageImage, {preview});
        }
        descriptors.CommitDescriptorUpdates();
    }

    VkMemoryBarrier source{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    source.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    source.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkImageMemoryBarrier target{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    target.oldLayout = m_DebugImage.GetImageLayout();
    target.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    target.srcAccessMask = target.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    target.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    target.srcQueueFamilyIndex = target.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    target.image = m_DebugImage.GetImage();
    target.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 8};
    frame.command.PipelineBarrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {source}, {}, {target});
    m_DebugImage.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
    frame.command.EnsureComputeShader(*m_DebugShader, {frame.scene.GetGlobalDescriptorSetLayout(), m_DebugLayout});
    const auto size = m_DebugImage.GetImageDimension();
    frame.command.DispatchCompute(*m_DebugShader, (size.width + 7) / 8, (size.height + 7) / 8, 1,
        {frame.scene.GetGlobalDescriptorSet(), m_DebugSets[frame.slot]});
    source.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    source.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    frame.command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, {source});
    m_DebugReady.store(true, std::memory_order_release);
    return true;
}

void VansVKHair::AppendDebugWrite(VansFrameSubmitNode& node, bool written)
{
    if (written)
        node.resources.push_back({"HairDebugPreview", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, VansPhysicalResourceIdentity::ForImage(m_DebugImage.GetImage())});
}
}
