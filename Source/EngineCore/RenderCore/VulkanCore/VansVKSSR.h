#pragma once

#include "VansVKBuffer.h"
#include <glm/glm.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace VansGraphics
{
    class VansComputeShader;
    class VansRenderPassManager;
    class VansTexture;
    class VansVKCommandBuffer;
    class VansVKImage;

    class VansVKSSR
    {
    public:
        enum class Target : std::size_t
        {
            HitDistance, Radiance, HistoryA, HistoryB, SurfaceA, SurfaceB, Result, Count
        };

        struct NamedImage
        {
            const char* name;
            VansVKImage* image;
        };

        struct BufferHandles
        {
            VkBuffer rayList;
            VkBuffer traceControl;
        };

        static constexpr std::size_t TargetCount = static_cast<std::size_t>(Target::Count);

        VansVKSSR();
        ~VansVKSSR();

        void Initialize(VkDevice& device, VkQueue graphics, VansVKCommandBuffer& maintenance,
            VkExtent2D extent, VansRenderPassManager& passes, VansVKImage* hzb);
        void BindGBufferAtIdle(VansRenderPassManager& passes);
        void ReleaseAtIdle(VkDevice& device);
        void Record(VansVKCommandBuffer& commands, std::uint32_t slot,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, const glm::vec2& jitterDelta);

        VansVKImage* Image(Target target) const;
        std::array<NamedImage, TargetCount> Images() const;
        BufferHandles GetBuffers() const;

    private:
        bool Allocate(VkDevice& device, VkQueue graphics, VansVKCommandBuffer& maintenance);

        std::array<std::unique_ptr<VansTexture>, TargetCount> m_Targets;
        VansVKImage* m_HZB = nullptr;
        VkExtent2D m_Extent{};
        VkExtent2D m_TraceExtent{};
        VansVKBuffer m_RayList;
        VansVKBuffer m_TraceControl;
        VkDescriptorSetLayout m_TraceLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_TemporalLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_TraceSets;
        std::vector<VkDescriptorSet> m_TemporalSets;
        VansComputeShader* m_ClassifyShader = nullptr;
        VansComputeShader* m_PrepareIndirectShader = nullptr;
        VansComputeShader* m_TraceShader = nullptr;
        VansComputeShader* m_TemporalShader = nullptr;
    };
}
