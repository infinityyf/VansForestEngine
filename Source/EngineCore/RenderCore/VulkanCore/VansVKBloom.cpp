#include "VansVKBloom.h"

#include "../../Util/VansProfiler.h"
#include "VansDescriptorSetLayouts.h"
#include "VansShader.h"
#include "VansTexture.h"
#include "VansVKCommandBuffer.h"
#include "VansVKDescriptorManager.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace VansGraphics
{
    namespace
    {
        using Target = VansVKBloom::Target;
        constexpr std::array<std::uint32_t, VansVKBloom::TargetCount> Divisors{2, 2, 4, 8, 16, 2, 4, 8, 2, 2, 2, 2};
        constexpr std::array<const char*, VansVKBloom::TargetCount> Names{
            "Runtime.PostProcess.Bloom.Prefilter",
            "Runtime.PostProcess.Bloom.Mip0",
            "Runtime.PostProcess.Bloom.Mip1",
            "Runtime.PostProcess.Bloom.Mip2",
            "Runtime.PostProcess.Bloom.Mip3",
            "Runtime.PostProcess.Bloom.Upsample.Mip0",
            "Runtime.PostProcess.Bloom.Upsample.Mip1",
            "Runtime.PostProcess.Bloom.Upsample.Mip2",
            "Runtime.PostProcess.Bloom.Base",
            "Runtime.PostProcess.Bloom.Result",
            "Runtime.PostProcess.Bloom.Streak.Ping",
            "Runtime.PostProcess.Bloom.Streak.Pong"
        };
        constexpr std::array DownsampleInputs{Target::Prefilter, Target::Mip0, Target::Mip1, Target::Mip2};
        constexpr std::array DownsampleOutputs{Target::Mip0, Target::Mip1, Target::Mip2, Target::Mip3};
        constexpr std::array UpsampleLow{Target::Mip3, Target::UpsampleMip2, Target::UpsampleMip1, Target::UpsampleMip0};
        constexpr std::array UpsampleHigh{Target::Mip2, Target::Mip1, Target::Mip0, Target::Prefilter};

        VkDescriptorImageInfo ImageInfo(VansVKImage& image, VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL)
        {
            return {image.GetSampler(), image.GetImageView(), layout};
        }

        VkDescriptorBufferInfo BufferInfo(const VansVKBuffer& buffer)
        {
            return {buffer.GetNativeBuffer(), 0, buffer.GetBufferSize()};
        }
    }

    VansVKBloom::VansVKBloom() = default;
    VansVKBloom::~VansVKBloom() = default;

    void VansVKBloom::Initialize(VkDevice& device, VansVKCommandBuffer& maintenance, VkExtent2D extent,
        VansComputeShader* prefilter, VansComputeShader* downsample, VansComputeShader* upsample,
        VansComputeShader* shape, VansComputeShader* streak, const VansBloomParamsGPU& initialParams, const VansBloomShapeParamsGPU& initialShape,
        bool preserveMipPreviews)
    {
        const auto count = preserveMipPreviews ? TargetCount : static_cast<std::size_t>(Target::Result);
        for (std::size_t i = 0; i < count; ++i)
        {
            auto texture = std::make_unique<VansTexture>();
            if (!texture->InitTextureWithoutData(maintenance,
                (std::max)(extent.width / Divisors[i], 1u), (std::max)(extent.height / Divisors[i], 1u), 1,
                VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
                throw std::runtime_error("Bloom target allocation failed");
            m_Targets[i] = std::move(texture);
        }

        m_Prefilter.shader = prefilter;
        m_Downsample.shader = downsample;
        m_Upsample.shader = upsample;
        m_Shape.shader = shape;
        m_Streak.shader = streak;
        if (!prefilter || !downsample || !upsample)
            throw std::runtime_error("Required Bloom compute shaders are missing");

        constexpr std::uint32_t slotCount = VansCommandRecordingConfig::MaximumFramesInFlight;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_BloomPrefilter(m_Prefilter.layout, m_Prefilter.sets, slotCount);
        VansDescriptorSetLayoutFactory::CreateAndAllocate_BloomDownsample(m_Downsample.layout, m_Downsample.sets, MipCount);
        VansDescriptorSetLayoutFactory::CreateAndAllocate_BloomUpsample(m_Upsample.layout, m_Upsample.sets, slotCount * MipCount);
        if (shape)
            VansDescriptorSetLayoutFactory::CreateAndAllocate_BloomShape(m_Shape.layout, m_Shape.sets, slotCount);
        if (!streak)
            throw std::runtime_error("Required Bloom streak compute shader is missing");
        // 只读源/可写目标与既有 Downsample 描述符合同相同，不另造一套 Layout。
        VansDescriptorSetLayoutFactory::CreateAndAllocate_BloomDownsample(m_Streak.layout, m_Streak.sets, 3);
        if (m_Prefilter.sets.size() != slotCount || m_Downsample.sets.size() != MipCount ||
            m_Upsample.sets.size() != slotCount * MipCount || m_Streak.sets.size() != 3 ||
            (shape && m_Shape.sets.size() != slotCount))
            throw std::runtime_error("Bloom frame descriptor allocation failed");

        constexpr VkBufferUsageFlags usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        for (auto& slot : m_Slots)
        {
            if (!slot.params.CreatVulkanBuffer(device, sizeof(initialParams), VK_FORMAT_R32_SFLOAT, usage, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ||
                !slot.params.SetBufferData(&initialParams, 0, sizeof(initialParams)))
                throw std::runtime_error("Bloom parameter buffer initialization failed");
            slot.uploadedParams = initialParams;
            if (!m_Shape.sets.empty())
            {
                if (!slot.shape.CreatVulkanBuffer(device, sizeof(initialShape), VK_FORMAT_R32_SFLOAT, usage, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ||
                    !slot.shape.SetBufferData(&initialShape, 0, sizeof(initialShape)))
                    throw std::runtime_error("Bloom shape parameter buffer initialization failed");
                slot.uploadedShape = initialShape;
            }
        }

        BindDownsample();
        for (std::uint32_t slot = 0; slot < slotCount; ++slot)
            BindFrameSlot(slot);
        m_Ready = true;
    }

    void VansVKBloom::ReleaseAtIdle(VkDevice& device)
    {
        auto& descriptors = *VansVKDescriptorManager::GetInstance();
        for (Stage* stage : {&m_Prefilter, &m_Downsample, &m_Upsample, &m_Shape, &m_Streak})
        {
            descriptors.DestroyDescriptorSet(stage->sets);
            descriptors.ReleaseDescriptorSetLayout(stage->layout);
            stage->shader = nullptr;
        }
        for (auto& slot : m_Slots)
        {
            slot.params.DestroyVulkanBuffer(device);
            slot.shape.DestroyVulkanBuffer(device);
            slot.sourceAllocation = 0;
            slot.sourceLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            slot.shapeActive=false;
            slot.streakTarget=-1;
        }
        for (auto& target : m_Targets)
            target.reset();
        m_Ready = false;
        m_ShapeRecorded = false;
    }

    VansVKImage* VansVKBloom::Image(Target target) const
    {
        if (target == Target::Result && !m_Targets[static_cast<std::size_t>(target)]) target = Target::Mip0;
        const auto& texture = m_Targets[static_cast<std::size_t>(target)];
        return texture ? &texture->GetImage() : nullptr;
    }

    std::array<VansVKBloom::NamedImage, VansVKBloom::TargetCount> VansVKBloom::Images() const
    {
        std::array<NamedImage, TargetCount> images{};
        for (std::size_t i = 0; i < images.size(); ++i)
            images[i] = {Names[i], (i == static_cast<std::size_t>(Target::Base) && !m_ShapeRecorded) ||
                (i == static_cast<std::size_t>(Target::Mip0) && Image(Target::Result) == Image(Target::Mip0)) ? nullptr : Image(static_cast<Target>(i))};
        return images;
    }

    VansVKBloom::Target VansVKBloom::StreakTarget(bool ping) const
    {
        // Both half-resolution mips have their last reader before the streak pass.
        const auto separate = ping ? Target::StreakPing : Target::StreakPong;
        return Image(separate) ? separate : (ping ? Target::UpsampleMip0 : Target::Prefilter);
    }

    void VansVKBloom::BindDownsample()
    {
        auto& descriptors = *VansVKDescriptorManager::GetInstance();
        descriptors.BeginDescriptorUpdate();
        for (std::uint32_t mip = 0; mip < MipCount; ++mip)
        {
            const auto set = m_Downsample.sets[mip];
            descriptors.WriteImageDescriptor(set, BLOOM_DOWNSAMPLE_BINDING_SRC, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {ImageInfo(*Image(DownsampleInputs[mip]))});
            descriptors.WriteImageDescriptor(set, BLOOM_DOWNSAMPLE_BINDING_DST, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                {ImageInfo(*Image(DownsampleOutputs[mip]))});
        }
        const auto ping = StreakTarget(true), pong = StreakTarget(false);
        const std::array streakInputs{Target::Prefilter, ping, pong};
        const std::array streakOutputs{ping, pong, ping};
        for (std::uint32_t i = 0; i < streakInputs.size(); ++i)
        {
            descriptors.WriteImageDescriptor(m_Streak.sets[i], BLOOM_DOWNSAMPLE_BINDING_SRC,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {ImageInfo(*Image(streakInputs[i]))});
            descriptors.WriteImageDescriptor(m_Streak.sets[i], BLOOM_DOWNSAMPLE_BINDING_DST,
                VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {ImageInfo(*Image(streakOutputs[i]))});
        }
        descriptors.CommitDescriptorUpdates();
    }

    void VansVKBloom::BindFrameSlot(std::uint32_t slot)
    {
        auto& descriptors = *VansVKDescriptorManager::GetInstance();
        const auto& frame = m_Slots[slot];
        const auto prefilter = m_Prefilter.sets[slot];
        descriptors.BeginDescriptorUpdate();
        descriptors.WriteImageDescriptor(prefilter, BLOOM_PREFILTER_BINDING_DST, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            {ImageInfo(*Image(Target::Prefilter))});
        descriptors.WriteBufferDescriptor(prefilter, BLOOM_PREFILTER_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            {BufferInfo(frame.params)});

        const bool hasShape = !m_Shape.sets.empty();
        const std::array outputs{Target::UpsampleMip2, Target::UpsampleMip1, Target::UpsampleMip0,
            frame.shapeActive ? Target::Base : Target::Result};
        for (std::uint32_t mip = 0; mip < MipCount; ++mip)
        {
            const auto set = m_Upsample.sets[slot * MipCount + mip];
            descriptors.WriteImageDescriptor(set, BLOOM_UPSAMPLE_BINDING_SRC_LO, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {ImageInfo(*Image(UpsampleLow[mip]))});
            descriptors.WriteImageDescriptor(set, BLOOM_UPSAMPLE_BINDING_SRC_HI, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {ImageInfo(*Image(UpsampleHigh[mip]))});
            descriptors.WriteImageDescriptor(set, BLOOM_UPSAMPLE_BINDING_DST, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                {ImageInfo(*Image(outputs[mip]))});
            descriptors.WriteBufferDescriptor(set, BLOOM_UPSAMPLE_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                {BufferInfo(frame.params)});
        }

        if (hasShape)
        {
            const auto set = m_Shape.sets[slot];
            descriptors.WriteImageDescriptor(set, BLOOM_SHAPE_BINDING_SRC, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {ImageInfo(*Image(Target::Base))});
            descriptors.WriteImageDescriptor(set, BLOOM_SHAPE_BINDING_DST, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                {ImageInfo(*Image(Target::Result))});
            descriptors.WriteBufferDescriptor(set, BLOOM_SHAPE_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                {BufferInfo(frame.shape)});
            descriptors.WriteImageDescriptor(set, BLOOM_SHAPE_BINDING_STREAK, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {ImageInfo(*Image(Target::Prefilter))});
        }
        descriptors.CommitDescriptorUpdates();
    }

    void VansVKBloom::BindSource(std::uint32_t slot, VansVKImage& source, VkImageLayout layout)
    {
        auto& frame = m_Slots[slot];
        const auto allocation = source.GetAllocationRevision();
        if (frame.sourceAllocation == allocation && frame.sourceLayout == layout)
            return;

        auto& descriptors = *VansVKDescriptorManager::GetInstance();
        descriptors.BeginDescriptorUpdate();
        descriptors.WriteImageDescriptor(m_Prefilter.sets[slot], BLOOM_PREFILTER_BINDING_SRC,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {ImageInfo(source, layout)});
        descriptors.CommitDescriptorUpdates();
        frame.sourceAllocation = allocation;
        frame.sourceLayout = layout;
    }

    void VansVKBloom::Record(VansVKCommandBuffer& commands, std::uint32_t slot, VansVKImage& source,
        VkImageLayout sourceLayout, VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
        const VansBloomParamsGPU& params, const VansBloomShapeParamsGPU& shape)
    {
        if (!m_Ready)
            return;
        VANS_GPU_SCOPE(commands.GetVKCommandBuffer(), "Bloom");
        // The renderer retires this slot before recording any of its frame writes.
        auto& frame = m_Slots[slot];
        const bool hasShape = !m_Shape.sets.empty();
        if (std::memcmp(&frame.uploadedParams, &params, sizeof(params)) != 0 &&
            frame.params.SetBufferData(&params, 0, sizeof(params)))
            frame.uploadedParams = params;
        if (hasShape && std::memcmp(&frame.uploadedShape, &shape, sizeof(shape)) != 0 &&
            frame.shape.SetBufferData(&shape, 0, sizeof(shape)))
            frame.uploadedShape = shape;
        BindSource(slot, source, sourceLayout);
        const bool shapeActive=hasShape && shape.m_Mode!=0 && shape.m_ShapeIntensity>0.0f && shape.m_ShapeBlend>0.0f &&
            (shape.m_Mode==static_cast<std::int32_t>(VansBloomShapeMode::Convolution)
                ? shape.m_PSFRadius>0.0f : shape.m_StreakLength>0.0f && shape.m_StreakAttenuation>0.0f);
        if(frame.shapeActive!=shapeActive)
        {
            frame.shapeActive=shapeActive;
            auto& descriptors=*VansVKDescriptorManager::GetInstance();
            descriptors.BeginDescriptorUpdate();
            descriptors.WriteImageDescriptor(m_Upsample.sets[slot*MipCount+MipCount-1],BLOOM_UPSAMPLE_BINDING_DST,
                VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,{ImageInfo(*Image(shapeActive?Target::Base:Target::Result))});
            descriptors.CommitDescriptorUpdates();
        }

        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
        const auto dispatch = [&](const Stage& stage, VkDescriptorSet set, Target output)
        {
            const auto extent = Image(output)->GetImageDimension();
            commands.DispatchCompute(*stage.shader, (extent.width + 7u) / 8u, (extent.height + 7u) / 8u, 1,
                {globalSet, set});
            commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {barrier});
        };

        commands.EnsureComputeShader(*m_Prefilter.shader, {globalLayout, m_Prefilter.layout});
        dispatch(m_Prefilter, m_Prefilter.sets[slot], Target::Prefilter);
        commands.EnsureComputeShader(*m_Downsample.shader, {globalLayout, m_Downsample.layout});
        for (std::uint32_t mip = 0; mip < MipCount; ++mip)
            dispatch(m_Downsample, m_Downsample.sets[mip], DownsampleOutputs[mip]);
        commands.EnsureComputeShader(*m_Upsample.shader, {globalLayout, m_Upsample.layout});
        const std::array outputs{Target::UpsampleMip2, Target::UpsampleMip1, Target::UpsampleMip0,
            shapeActive ? Target::Base : Target::Result};
        for (std::uint32_t mip = 0; mip < MipCount; ++mip)
            dispatch(m_Upsample, m_Upsample.sets[slot * MipCount + mip], outputs[mip]);
        m_ShapeRecorded=shapeActive;
        if (shapeActive)
        {
            if (shape.m_Mode == static_cast<std::int32_t>(VansBloomShapeMode::Anamorphic))
            {
                VANS_GPU_SCOPE(commands.GetVKCommandBuffer(), "Bloom Streak");
                const auto extent = Image(Target::Prefilter)->GetImageDimension();
                // 长度使用 1080p 输出参考像素；换分辨率或 DLSS 档位后保持视角尺度。
                const float radius = shape.m_StreakLength * (1.0f + shape.m_AnamorphicStretch) * float(extent.height) / 1080.0f;
                std::uint32_t steps = 1;
                while (steps < 16 && float(2u * ((1u << steps) - 1u)) < radius)
                    ++steps;
                const float stride = radius / float(2u * ((1u << steps) - 1u));
                const float attenuation = shape.m_StreakAttenuation;
                struct Step { float x, y, sideWeight, outerWeight; };
                static_assert(sizeof(Step) == 16, "BloomStreak push constant ABI");
                commands.EnsureComputeShader(*m_Streak.shader, {globalLayout, m_Streak.layout});
                for (std::uint32_t i = 0; i < steps; ++i)
                {
                    const float distance = stride * float(1u << i);
                    const Step step{std::cos(shape.m_ShapeAngleRadians) * distance / float(extent.width),
                        std::sin(shape.m_ShapeAngleRadians) * distance / float(extent.height),
                        4.0f * attenuation, attenuation * attenuation};
                    const auto set = m_Streak.sets[i == 0 ? 0 : (i % 2 ? 1 : 2)];
                    commands.DispatchCompute(*m_Streak.shader, (extent.width + 7u) / 8u, (extent.height + 7u) / 8u, 1,
                        {globalSet, set}, &step, sizeof(step));
                    commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {barrier});
                }
                const auto target = StreakTarget(steps % 2 != 0);
                if (frame.streakTarget != static_cast<int>(target))
                {
                    auto& descriptors = *VansVKDescriptorManager::GetInstance();
                    descriptors.BeginDescriptorUpdate();
                    descriptors.WriteImageDescriptor(m_Shape.sets[slot], BLOOM_SHAPE_BINDING_STREAK,
                        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {ImageInfo(*Image(target))});
                    descriptors.CommitDescriptorUpdates();
                    frame.streakTarget = static_cast<int>(target);
                }
            }
            VANS_GPU_SCOPE(commands.GetVKCommandBuffer(), "Bloom Shape");
            commands.EnsureComputeShader(*m_Shape.shader, {globalLayout, m_Shape.layout});
            dispatch(m_Shape, m_Shape.sets[slot], Target::Result);
        }
    }
}
