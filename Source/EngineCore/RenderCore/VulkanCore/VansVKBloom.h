#pragma once

#include "../../PostProcessCore/VansPostProcessProfile.h"
#include "../VansRenderRuntimeConfig.h"
#include "VansVKBuffer.h"
#include <array>
#include <cstddef>
#include <memory>
#include <vector>

namespace VansGraphics
{
    class VansComputeShader;
    class VansTexture;
    class VansVKCommandBuffer;
    class VansVKImage;

    class VansVKBloom
    {
    public:
        enum class Target : std::size_t
        {
            Prefilter, Mip0, Mip1, Mip2, Mip3, UpsampleMip0, UpsampleMip1, UpsampleMip2, Base, Result,
            StreakPing, StreakPong,
            Count
        };

        struct NamedImage
        {
            const char* name;
            VansVKImage* image;
        };

        static constexpr std::size_t TargetCount = static_cast<std::size_t>(Target::Count);

        VansVKBloom();
        ~VansVKBloom();

        void Initialize(VkDevice& device, VansVKCommandBuffer& maintenance, VkExtent2D extent,
            VansComputeShader* prefilter, VansComputeShader* downsample, VansComputeShader* upsample,
            VansComputeShader* shape, VansComputeShader* streak, const VansBloomParamsGPU& initialParams,
            const VansBloomShapeParamsGPU& initialShape, bool preserveMipPreviews = true);
        void ReleaseAtIdle(VkDevice& device);
        void Record(VansVKCommandBuffer& commands, std::uint32_t slot, VansVKImage& source, VkImageLayout sourceLayout,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
            const VansBloomParamsGPU& params, const VansBloomShapeParamsGPU& shape);

        VansVKImage* Image(Target target) const;
        std::array<NamedImage, TargetCount> Images() const;

    private:
        static constexpr std::uint32_t MipCount = 4;
        struct Stage
        {
            VansComputeShader* shader = nullptr;
            VkDescriptorSetLayout layout = VK_NULL_HANDLE;
            std::vector<VkDescriptorSet> sets;
        };

        struct FrameSlot
        {
            VansVKBuffer params;
            VansVKBuffer shape;
            VansBloomParamsGPU uploadedParams;
            VansBloomShapeParamsGPU uploadedShape;
            std::uint64_t sourceAllocation = 0;
            VkImageLayout sourceLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            bool shapeActive = false;
            int streakTarget = -1;
        };

        Target StreakTarget(bool ping) const;
        void BindDownsample();
        void BindFrameSlot(std::uint32_t slot);
        void BindSource(std::uint32_t slot, VansVKImage& source, VkImageLayout layout);

        std::array<std::unique_ptr<VansTexture>, TargetCount> m_Targets;
        std::array<FrameSlot, VansCommandRecordingConfig::MaximumFramesInFlight> m_Slots;
        Stage m_Prefilter;
        Stage m_Downsample;
        Stage m_Upsample;
        Stage m_Shape;
        Stage m_Streak;
        bool m_Ready = false;
        bool m_ShapeRecorded = false;
    };
}
