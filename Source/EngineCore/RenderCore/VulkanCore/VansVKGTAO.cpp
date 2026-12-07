#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKGTAO.h"
#include "../../../../EngineAssets/Shaders/GTAO/GTAODenoiseWorkLayout.h"

#include "VansDescriptorSetLayouts.h"
#include "VansRenderPass.h"
#include "VansShader.h"
#include "VansTexture.h"
#include "VansVKCommandBuffer.h"
#include "VansVKDescriptorManager.h"
#include "../VansRenderRuntimeConfig.h"
#include "../VansShaderManager.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"

#include <algorithm>
#include <stdexcept>

namespace VansGraphics
{
    VansVKGTAO::VansVKGTAO() = default;
    VansVKGTAO::~VansVKGTAO() = default;

    void VansVKGTAO::Initialize(VkPhysicalDevice physicalDevice, bool storageImageExtendedFormats,
        VansVKCommandBuffer& maintenance, VkExtent2D extent)
    {
        if (!storageImageExtendedFormats)
            throw std::runtime_error("GTAO requires storage image extended formats (RG16F)");

        m_Extent = extent;
        m_SearchExtent = { extent.width / 2u + extent.width % 2u, extent.height / 2u + extent.height % 2u };
        for (const auto format : { VK_FORMAT_R32_SFLOAT, VK_FORMAT_R16G16_SFLOAT })
        {
            VkFormatProperties properties{};
            vkGetPhysicalDeviceFormatProperties(physicalDevice, format, &properties);
            constexpr auto required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
            if ((properties.optimalTilingFeatures & required) != required)
                throw std::runtime_error("Unsupported GTAO storage/sampled image format " + std::to_string(format));
        }
        const auto create = [&](const char* name, VkFormat format, VkExtent2D size, std::uint32_t mipLimit)
        {
            auto texture = std::make_unique<VansTexture>();
            if (!texture->InitTextureWithoutData(maintenance, size.width, size.height, 1,
                format, VK_IMAGE_VIEW_TYPE_2D, mipLimit > 1, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, mipLimit))
                throw std::runtime_error(std::string("GTAO texture allocation failed: ") + name);
            return texture;
        };

        m_Depth = create("Runtime.GTAO.Depth", VK_FORMAT_R32_SFLOAT, m_Extent, VansGTAOParameters::MaximumDepthMipLevels);
        m_Parameters = VansGTAOParameters{};
        m_Parameters.mipCount = static_cast<std::int32_t>(m_Depth->GetImage().GetImageCreateInfo().mipLevels);
        m_Raw = create("Runtime.GTAO.Raw", VK_FORMAT_R16G16_SFLOAT, m_SearchExtent, 1);
        m_Result = create("Runtime.GTAO.Result", VK_FORMAT_R16G16_SFLOAT, m_Extent, 1);
        VANS_LOG("[GTAO] Search=" << m_SearchExtent.width << "x" << m_SearchExtent.height
            << " result=" << m_Extent.width << "x" << m_Extent.height << " fusedDenoiseUpsample=1");
        // Packed four 2-bit connections. FP32 stores this integer exactly and uses
        // the framework's float sampler without integer/linear-filter conflicts.
        m_Edges = create("Runtime.GTAO.Edges", VK_FORMAT_R32_SFLOAT, m_SearchExtent, 1);

        constexpr auto frameSetCount = VansCommandRecordingConfig::MaximumFramesInFlight;
        const auto depthSetCount = static_cast<std::uint32_t>(m_Parameters.mipCount) * frameSetCount;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_GTAODepth(
            m_DepthStage.layout, m_DepthStage.sets, depthSetCount);
        VansDescriptorSetLayoutFactory::CreateAndAllocate_GTAOMain(
            m_MainStage.layout, m_MainStage.sets, frameSetCount);
        VansDescriptorSetLayoutFactory::CreateAndAllocate_GTAODenoise(
            m_DenoiseStage.layout, m_DenoiseStage.sets, frameSetCount);
        if (m_DepthStage.sets.size() != depthSetCount ||
            m_MainStage.sets.size() != frameSetCount || m_DenoiseStage.sets.size() != frameSetCount)
            throw std::runtime_error("GTAO frame descriptor allocation failed");

        auto& shaders = VansShaderManager::Get();
        m_DepthStage.shader = shaders.FindComputeShader("GTAODepth");
        m_MainStage.shader = shaders.FindComputeShader("GTAOMain");
        m_DenoiseStage.shader = shaders.FindComputeShader("GTAODenoise");
        if (!m_DepthStage.shader || !m_MainStage.shader || !m_DenoiseStage.shader)
            throw std::runtime_error("Required GTAO compute shaders are missing");
    }

    void VansVKGTAO::ReleaseAtIdle()
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        for (auto* stage : { &m_DepthStage, &m_MainStage, &m_DenoiseStage })
        {
            descriptors->DestroyDescriptorSet(stage->sets);
            descriptors->ReleaseDescriptorSetLayout(stage->layout);
            stage->shader = nullptr;
        }
        m_Depth.reset();
        m_Raw.reset();
        m_Edges.reset();
        m_Result.reset();
    }

    VansVKGTAO::Images VansVKGTAO::GetImages() const
    {
        return {
            m_Depth ? &m_Depth->GetImage() : nullptr,
            m_Edges ? &m_Edges->GetImage() : nullptr,
            m_Raw ? &m_Raw->GetImage() : nullptr,
            m_Result ? &m_Result->GetImage() : nullptr
        };
    }

    void VansVKGTAO::BindGBufferAtIdle(VansRenderPassManager& gbuffer)
    {
        // Frame count may be reconfigured between unloading and loading scenes.
        if (!m_Result)
            return;

        auto& depth = m_Depth->GetImage();
        auto& raw = m_Raw->GetImage();
        auto& edges = m_Edges->GetImage();
        auto& result = m_Result->GetImage();
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        const auto sampled = [&](VkDescriptorSet set, std::uint32_t binding, VansVKImage& image, VkImageLayout layout)
        {
            descriptors->WriteImageDescriptor(set, binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{ image.GetSampler(), image.GetImageView(), layout }});
        };
        const auto storage = [&](VkDescriptorSet set, std::uint32_t binding, VkImageView view)
        {
            descriptors->WriteImageDescriptor(set, binding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                {{ VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL }});
        };
        const auto mipCount = static_cast<std::uint32_t>(m_Parameters.mipCount);
        for (std::uint32_t slot = 0; slot < gbuffer.GetGBufferFrameTargetCount(); ++slot)
        {
            auto& normal = gbuffer.GetNormal(slot);
            auto& material = gbuffer.GetGbuffer1(slot);
            auto& position = gbuffer.GetGbuffer2(slot);
            for (std::uint32_t mip = 0; mip < mipCount; ++mip)
            {
                const auto set = m_DepthStage.sets[slot * mipCount + mip];
                sampled(set, GTAO_DEPTH_POSITION, position, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                const auto sourceView = mipCount == 1
                    ? depth.GetImageView() : depth.GetImageMipView(mip > 0 ? mip - 1 : 0);
                descriptors->WriteImageDescriptor(set, GTAO_DEPTH_SOURCE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    {{ depth.GetSampler(), sourceView, VK_IMAGE_LAYOUT_GENERAL }});
                storage(set, GTAO_DEPTH_RESULT, mipCount == 1 ? depth.GetImageView() : depth.GetImageMipView(mip));
            }

            const auto mainSet = m_MainStage.sets[slot];
            sampled(mainSet, GTAO_MAIN_NORMAL, normal, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            sampled(mainSet, GTAO_MAIN_MATERIAL, material, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            sampled(mainSet, GTAO_MAIN_POSITION, position, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            sampled(mainSet, GTAO_MAIN_DEPTH, depth, VK_IMAGE_LAYOUT_GENERAL);
            storage(mainSet, GTAO_MAIN_RAW, raw.GetImageView());
            storage(mainSet, GTAO_MAIN_EDGES, edges.GetImageView());

            const auto denoiseSet = m_DenoiseStage.sets[slot];
            sampled(denoiseSet, GTAO_DENOISE_RAW, raw, VK_IMAGE_LAYOUT_GENERAL);
            sampled(denoiseSet, GTAO_DENOISE_EDGES, edges, VK_IMAGE_LAYOUT_GENERAL);
            sampled(denoiseSet, GTAO_DENOISE_NORMAL, normal, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            sampled(denoiseSet, GTAO_DENOISE_MATERIAL, material, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            sampled(denoiseSet, GTAO_DENOISE_POSITION, position, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            storage(denoiseSet, GTAO_DENOISE_RESULT, result.GetImageView());
        }
        descriptors->CommitDescriptorUpdates();
    }

    void VansVKGTAO::RecordDepth(VansVKCommandBuffer& commands, std::uint32_t slot,
        VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, bool asyncCompute)
    {
        VANS_GPU_SCOPE_LANE(commands.GetVKCommandBuffer(), "GTAO.Depth",
            asyncCompute ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);
        if (!asyncCompute)
        {
            VkMemoryBarrier inputBarrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
            inputBarrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            inputBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            commands.PipelineBarrier(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { inputBarrier });
        }

        auto& shader = *m_DepthStage.shader;
        commands.EnsureComputeShader(shader, { globalLayout, m_DepthStage.layout });
        const auto mipCount = static_cast<std::uint32_t>(m_Parameters.mipCount);
        for (std::uint32_t mip = 0; mip < mipCount; ++mip)
        {
            auto parameters = m_Parameters;
            parameters.sourceMip = static_cast<std::int32_t>(mip) - 1;
            shader.SetPushConstantData(&parameters);
            const auto width = (std::max)(1u, m_Extent.width >> mip);
            const auto height = (std::max)(1u, m_Extent.height >> mip);
            commands.DispatchCompute(shader, (width + 7) / 8, (height + 7) / 8, 1,
                { globalSet, m_DepthStage.sets[slot * mipCount + mip] });
            VkMemoryBarrier mipBarrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
            mipBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            mipBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { mipBarrier });
        }
    }

    void VansVKGTAO::RecordMain(VansVKCommandBuffer& commands, std::uint32_t slot,
        VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, bool asyncCompute)
    {
        VANS_GPU_SCOPE_LANE(commands.GetVKCommandBuffer(), "GTAO.Main",
            asyncCompute ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);
        auto& shader = *m_MainStage.shader;
        shader.SetPushConstantData(&m_Parameters);
        commands.EnsureComputeShader(shader, { globalLayout, m_MainStage.layout });
        // AO 工作网格为半尺寸；降噪在同一 dispatch 内覆盖全部原尺寸输出。
        commands.DispatchCompute(shader, (m_SearchExtent.width + 7) / 8, (m_SearchExtent.height + 7) / 8, 1,
            { globalSet, m_MainStage.sets[slot] });
        VkMemoryBarrier rawBarrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        rawBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        rawBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { rawBarrier });
    }

    void VansVKGTAO::RecordDenoise(VansVKCommandBuffer& commands, std::uint32_t slot,
        VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, bool asyncCompute)
    {
        VANS_GPU_SCOPE_LANE(commands.GetVKCommandBuffer(), "GTAO.Denoise",
            asyncCompute ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);
        auto& shader = *m_DenoiseStage.shader;
        commands.EnsureComputeShader(shader, { globalLayout, m_DenoiseStage.layout });
        commands.DispatchCompute(shader,
            (m_SearchExtent.width + GTAO_DENOISE_GROUP_SIZE_X - 1) / GTAO_DENOISE_GROUP_SIZE_X,
            (m_SearchExtent.height + GTAO_DENOISE_GROUP_SIZE_Y - 1) / GTAO_DENOISE_GROUP_SIZE_Y, 1,
            { globalSet, m_DenoiseStage.sets[slot] });
        if (!asyncCompute)
        {
            VkMemoryBarrier outputBarrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
            outputBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            outputBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, { outputBarrier });
        }
    }
}
