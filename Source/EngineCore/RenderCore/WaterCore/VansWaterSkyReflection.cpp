#include "VansWaterSkyReflection.h"

#include "../CloudCore/VansVolumetricCloudSystem.h"
#include "../ReflectionProbeCore/VansReflectionProbeSystem.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../../Util/VansLog.h"
#include <algorithm>
#include <string>

namespace VansGraphics
{
    namespace
    {
        void Transition(VansVKCommandBuffer& commandBuffer, VansVKImage& image,
            VkAccessFlags sourceAccess, VkAccessFlags destinationAccess,
            VkPipelineStageFlags sourceStage, VkPipelineStageFlags destinationStage,
            VkImageLayout layout)
        {
            const bool undefined = image.GetImageLayout() == VK_IMAGE_LAYOUT_UNDEFINED;
            image.SetImageMemoryBarrier(commandBuffer,
                undefined ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : sourceStage,
                destinationStage,
                {image.GetImage(), undefined ? 0u : sourceAccess, destinationAccess,
                 image.GetImageLayout(), layout, VK_QUEUE_FAMILY_IGNORED,
                 VK_QUEUE_FAMILY_IGNORED, VK_IMAGE_ASPECT_COLOR_BIT});
        }
    }

    bool VansWaterSkyReflection::Initialize(VansVKDevice& device)
    {
        Shutdown();
        m_Device = &device;
        m_CaptureShader = VansShaderManager::Get().FindComputeShader("WaterSkyCapture");
        m_FilterShader = VansShaderManager::Get().FindComputeShader("ReflectionProbePrefilter");
        auto fail = [&]() { Shutdown(); return false; };
        if (!m_CaptureShader || !m_FilterShader) return fail();
        VkDevice logicalDevice = device.GetLogicDevice();
        std::vector<VkDescriptorSet> captureSets, filterSets;
        constexpr std::uint32_t frameCount = VansCommandRecordingConfig::MaximumFramesInFlight;
        if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom({
            {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}
        }, m_CaptureLayout, captureSets, frameCount)) return fail();
        for (std::uint32_t slot = 0; slot < frameCount; ++slot)
            m_Frames[slot].captureSet = captureSets[slot];
        if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom({
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}
        }, m_FilterLayout, filterSets, frameCount * MipCount)) return fail();
        for (std::uint32_t slot = 0; slot < frameCount; ++slot)
            for (std::uint32_t mip = 0; mip < MipCount; ++mip)
                m_Frames[slot].filterSets[mip] = filterSets[slot * MipCount + mip];
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        for (FrameResources& frame : m_Frames)
        {
            const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
            if (!frame.radiance.CreateVulkanImage(logicalDevice, {Resolution, Resolution, 1},
                VK_FORMAT_R16G16B16A16_SFLOAT, 1, 1, VK_IMAGE_TYPE_2D, usage,
                VK_SAMPLE_COUNT_1_BIT, true, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE) ||
                !frame.specular.CreateVulkanImage(logicalDevice, {Resolution, Resolution, 1},
                VK_FORMAT_R16G16B16A16_SFLOAT, MipCount, 1, VK_IMAGE_TYPE_2D, usage,
                VK_SAMPLE_COUNT_1_BIT, true, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
                return fail();
            frame.radianceStorage = frame.radiance.CreateMipArrayView(logicalDevice, 0);
            frame.radianceCubeArray = frame.radiance.CreateCubeMipView(logicalDevice, 0);
            if (!frame.radianceStorage || !frame.radianceCubeArray) return fail();
            for (std::uint32_t mip = 0; mip < MipCount; ++mip)
            {
                frame.specularStorage[mip] = frame.specular.CreateMipArrayView(logicalDevice, mip);
                if (!frame.specularStorage[mip]) return fail();
            }
            const auto slot = static_cast<std::uint32_t>(&frame - m_Frames.data());
            VANS_LOG("[WaterSkyReflection] slot=" << slot << " radiance=" << frame.radiance.GetImage()
                << " specular=" << frame.specular.GetImage());
            descriptors->BeginDescriptorUpdate();
            descriptors->WriteImageDescriptor(frame.captureSet, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                {{VK_NULL_HANDLE, frame.radianceStorage, VK_IMAGE_LAYOUT_GENERAL}});
            for (std::uint32_t mip = 0; mip < MipCount; ++mip)
            {
                descriptors->WriteImageDescriptor(frame.filterSets[mip], 0,
                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    {{frame.radiance.GetSampler(), frame.radianceCubeArray, VK_IMAGE_LAYOUT_GENERAL}});
                descriptors->WriteImageDescriptor(frame.filterSets[mip], 1,
                    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    {{VK_NULL_HANDLE, frame.specularStorage[mip], VK_IMAGE_LAYOUT_GENERAL}});
            }
            descriptors->CommitDescriptorUpdates();
        }
        VANS_LOG("[WaterSkyReflection] Private per-frame 128x128x6 HDR capture ready; global IBL unchanged");
        return true;
    }

    bool VansWaterSkyReflection::Record(VansVKCommandBuffer& commandBuffer,
        VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
        VansVolumetricCloudSystem& clouds, const glm::vec3& originRelativeToCamera)
    {
        if (!m_Device || !globalLayout || !globalSet) return false;
        const std::uint32_t slot = m_Device->GetFrameResourceSlot();
        const auto input = clouds.GetSamplingResources(slot);
        if (!input.parameters.buffer || !input.mainNoise.imageView || !input.detailNoise.imageView)
            return false;
        const glm::vec3 captureOrigin = m_Device->GetCurrentRenderViewSnapshot().position + originRelativeToCamera;
        if (!m_History.Prepare(slot, captureOrigin)) return true;
        FrameResources& frame = m_Frames[slot];
        const bool firstCapture = frame.specular.GetImageLayout() == VK_IMAGE_LAYOUT_UNDEFINED;
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        // 仅更新已回收帧槽的私有 set，不改动云或天空的全局 set。
        descriptors->BeginDescriptorUpdate();
        descriptors->WriteBufferDescriptor(frame.captureSet, 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            {input.parameters});
        descriptors->WriteImageDescriptor(frame.captureSet, 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {input.mainNoise});
        descriptors->WriteImageDescriptor(frame.captureSet, 4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {input.detailNoise});
        descriptors->CommitDescriptorUpdates();
        // 每次更新完整覆盖六面和全部 mip；拒绝提交后由 History 强制重建。
        frame.radiance.SetTrackedImageLayout(VK_IMAGE_LAYOUT_UNDEFINED);
        frame.specular.SetTrackedImageLayout(VK_IMAGE_LAYOUT_UNDEFINED);
        Transition(commandBuffer, frame.radiance, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_IMAGE_LAYOUT_GENERAL);
        commandBuffer.EnsureComputeShader(*m_CaptureShader, {globalLayout, m_CaptureLayout});
        const CapturePushConstants capture{glm::vec4(originRelativeToCamera, 0.0f)};
        commandBuffer.DispatchCompute(*m_CaptureShader, Resolution / 8, Resolution / 8, 6,
            {globalSet, frame.captureSet}, &capture, sizeof(capture));
        Transition(commandBuffer, frame.radiance, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_IMAGE_LAYOUT_GENERAL);
        Transition(commandBuffer, frame.specular, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_IMAGE_LAYOUT_GENERAL);
        commandBuffer.EnsureComputeShader(*m_FilterShader, {m_FilterLayout});
        for (std::uint32_t mip = 0; mip < MipCount; ++mip)
        {
            VansReflectionProbeSystem::PrefilterPushConstants filter{};
            // 现有过滤器以 roughness>0.999 选择漫反射；本资源全部 mip 都是镜面。
            filter.roughness = (std::min)(float(mip) / float(MipCount - 1), 0.999f);
            filter.outputSize = Resolution >> mip;
            filter.cubeCount = 1;
            filter.sampleCount = mip == 0 ? 1 : 64;
            commandBuffer.DispatchCompute(*m_FilterShader, (filter.outputSize + 7) / 8,
                (filter.outputSize + 7) / 8, 6, {frame.filterSets[mip]}, &filter, sizeof(filter));
        }
        Transition(commandBuffer, frame.specular, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_IMAGE_LAYOUT_GENERAL);
        if (firstCapture)
            VANS_LOG("[WaterSkyReflection] Six-face capture and 8 specular mips recorded for slot=" << slot);
        return true;
    }

    VkDescriptorImageInfo VansWaterSkyReflection::SpecularDescriptor(std::uint32_t slot)
    {
        auto& image = m_Frames.at(slot).specular;
        return {image.GetSampler(), image.GetImageView(), VK_IMAGE_LAYOUT_GENERAL};
    }

    VansWaterSkyReflection::ResourceImages VansWaterSkyReflection::Images(std::uint32_t slot)
    {
        return {m_Frames.at(slot).radiance.GetImage(), m_Frames.at(slot).specular.GetImage()};
    }

    void VansWaterSkyReflection::Shutdown()
    {
        m_History = {};
        if (!m_Device) return;
        VkDevice device = m_Device->GetLogicDevice();
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        std::vector<VkDescriptorSet> sets;
        for (FrameResources& frame : m_Frames)
        {
            if (frame.captureSet) sets.push_back(frame.captureSet);
            frame.captureSet = VK_NULL_HANDLE;
            for (VkDescriptorSet& set : frame.filterSets)
            {
                if (set) sets.push_back(set);
                set = VK_NULL_HANDLE;
            }
        }
        if (!sets.empty()) descriptors->DestroyDescriptorSet(sets);
        for (FrameResources& frame : m_Frames)
        {
            VansVKImage::DestroyImageView(device, frame.radianceStorage);
            VansVKImage::DestroyImageView(device, frame.radianceCubeArray);
            for (VkImageView& view : frame.specularStorage)
                VansVKImage::DestroyImageView(device, view);
            frame.radiance.DestroyVulkanImage(device);
            frame.specular.DestroyVulkanImage(device);
        }
        if (m_CaptureLayout) descriptors->ReleaseDescriptorSetLayout(m_CaptureLayout);
        if (m_FilterLayout) descriptors->ReleaseDescriptorSetLayout(m_FilterLayout);
        m_CaptureLayout = m_FilterLayout = VK_NULL_HANDLE;
        m_CaptureShader = m_FilterShader = nullptr;
        m_Device = nullptr;
    }
}
