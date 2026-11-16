#pragma once

#include "VansVKBuffer.h"
#include "../VansRenderRuntimeConfig.h"

#include <glm/glm.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace VansGraphics
{
    class VansComputeShader;
    class VansVKCommandBuffer;
    class VansVKDevice;
    struct VansDrawSubmissionList;
    struct VansFrameSubmitNode;

    // 只拥有主 opaque 的逐槽 compact 资源；历史可见性快照由 Visibility owner 提供。
    class VansVKMainOpaqueDraw final
    {
    public:
        static constexpr std::uint32_t FrameSlotCount =
            VansCommandRecordingConfig::MaximumFramesInFlight;
        static constexpr std::uint32_t CompactLocalSize = 64;

        VansVKMainOpaqueDraw();
        ~VansVKMainOpaqueDraw();
        VansVKMainOpaqueDraw(const VansVKMainOpaqueDraw&) = delete;
        VansVKMainOpaqueDraw& operator=(const VansVKMainOpaqueDraw&) = delete;

        // 调用前当前槽必须已退休。submission 已 Sort+BuildBatches，firstInstance 尚为局部索引。
        // decisions={退休快照索引或 UINT32_MAX，本帧 frustumVisible}，不携带 CPU HiZ 结果。
        // 失败不修改 submission；成功后它保持冻结，直到所有 RecordDraws 完成。
        bool Prepare(VansVKDevice& device, std::uint32_t frameSlot,
            VkDescriptorSetLayout objectLayout, VkDescriptorSet sourceObjectSet,
            VansDrawSubmissionList& frozenSubmission,
            const std::vector<glm::uvec2>& decisions, std::uint32_t visibilityCount);

        // 在 graphics command、render pass 外执行；快照必须先于旧 visibility 的初始化被复制。
        bool RecordCompaction(VansVKCommandBuffer& command, VkBuffer retiredVisibilitySnapshot);
        void RecordDraws(VansVKCommandBuffer& command, const VansDrawSubmissionList& submission,
            std::size_t begin, std::size_t end) const;

        void AppendPrepareAndDrawResources(VansFrameSubmitNode& node) const;
        const VansVKBuffer& GetOutputBuffer() const;
        const VansVKBuffer& GetIndirectBuffer() const;
        std::array<VkBuffer, 3> GetInputBuffers() const;

        // 调用者负责排空引用这些资源的提交；objectLayout/sourceObjectSet 只是借用。
        void Release(VkDevice device);

    private:
        struct FrameSlot;
        const FrameSlot* ActiveFrame() const;
        bool EnsureComputeLayout();
        bool CreateFrame(FrameSlot& frame, VkDevice& device, VkDescriptorSetLayout objectLayout,
            std::uint32_t recordCapacity, std::uint32_t batchCapacity);
        static void ReleaseFrame(FrameSlot& frame, VkDevice& device);

        std::array<std::unique_ptr<FrameSlot>, FrameSlotCount> m_Frames;
        VkDevice m_Device = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_ComputeLayout = VK_NULL_HANDLE;
        VansComputeShader* m_CompactShader = nullptr;
        const VansDrawSubmissionList* m_Submission = nullptr;
        std::uint32_t m_ActiveSlot = 0;
        std::uint32_t m_InstanceCount = 0;
        std::uint32_t m_BatchCount = 0;
        std::uint32_t m_VisibilityCount = 0;
        bool m_Prepared = false;
        bool m_Recorded = false;
    };
}
