#pragma once

#include "VansReflectionProbeReadQueue.h"
#include "../VulkanCore/VansFrameSubmitOrchestrator.h"
#include "../VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansVKImage.h"

#include <array>
#include <atomic>
#include <memory>

namespace VansGraphics
{
    class VansVKDevice;
    struct VansReflectionProbePageSampler;
    struct VansReflectionProbePageAllocation
    {
        VkDeviceSize bytes = 0;
        std::shared_ptr<std::atomic<VkDeviceSize>> totalBytes;
        std::atomic<bool> released{false};
    };

    // 独立分配、完成后不可变的采样页。上传、帧槽和预览各自持有页引用。
    class VansReflectionProbeStreamPage
    {
    public:
        ~VansReflectionProbeStreamPage();
        VansReflectionProbeStreamPage(const VansReflectionProbeStreamPage&) = delete;
        VansReflectionProbeStreamPage& operator=(const VansReflectionProbeStreamPage&) = delete;

        bool AcceptCube(uint32_t layer, VansReflectionProbeReadResult&& content);
        void Cancel();
        VkDeviceSize AllocationBytes() const { return m_Allocation ? m_Allocation->bytes : 0; }
        std::shared_ptr<const VansReflectionProbePageAllocation> AllocationLifetime() const { return m_Allocation; }
        VkDeviceSize SubmittedBytes() const { return m_SubmittedBytes; }
        bool IsReady() const { return m_Ready; }
        bool IsCancelled() const { return m_Cancelled; }
        VkDescriptorImageInfo Descriptor();
        VkImageView PreviewFaceView(uint32_t layer, uint32_t mip);
        VansVKImage* ReadyImage() { return m_Ready ? &m_Image : nullptr; }
        VansQueueTimelinePoint CompletionPoint() const { return m_Ready ? m_CompletionPoint : VansQueueTimelinePoint{}; }

    private:
        friend class VansReflectionProbePageUpload;
        explicit VansReflectionProbeStreamPage(VkDevice device) : m_Device(device) {}
        struct Cursor
        {
            uint32_t cube = 0;
            uint32_t surface = 0;
            uint32_t row = 0;
        };

        VkDevice m_Device;
        VansVKImage m_Image;
        std::shared_ptr<VansReflectionProbePageSampler> m_Sampler;
        std::vector<VansReflectionProbeCacheSurface> m_Surfaces;
        std::vector<Vans::VansReadBufferLease> m_Cubes;
        std::vector<VkImageView> m_PreviewViews;
        VkDeviceSize m_CubeBytes = 0;
        std::shared_ptr<VansReflectionProbePageAllocation> m_Allocation;
        VkDeviceSize m_SubmittedBytes = 0;
        Cursor m_Cursor;
        VansQueueTimelinePoint m_CompletionPoint;
        bool m_Ready = false;
        bool m_Cancelled = false;
    };

    // RenderThread 持有独立尾批命令、暂存和 fence。普通帧的 command pool 与 fence 不参与上传。
    class VansReflectionProbePageUpload
    {
    public:
        static constexpr VkDeviceSize BatchBytes = 1024 * 1024;
        static constexpr VkDeviceSize TargetPageBytes = 2 * BatchBytes;
        static constexpr uint32_t MaximumCubes = 8;
        enum class SubmitStatus { NoWork, Busy, Submitted, Failed };

        explicit VansReflectionProbePageUpload(VansVKDevice& device) : m_Device(device) {}
        ~VansReflectionProbePageUpload();
        VansReflectionProbePageUpload(const VansReflectionProbePageUpload&) = delete;
        VansReflectionProbePageUpload& operator=(const VansReflectionProbePageUpload&) = delete;

        std::shared_ptr<VansReflectionProbeStreamPage> Allocate(uint32_t resolution, uint32_t cubeCount,
            VkDeviceSize availableBytes, VkDeviceSize& requiredBytes);
        // 每次至多提交一个批次。调用方在既有队列所有者的帧尾调用，并在成功时提交可选 timeline 值。
        SubmitStatus SubmitNext(const std::shared_ptr<VansReflectionProbeStreamPage>& page,
            VansQueueTimelinePoint completion = {});
        // 只查询 fence。即使最后一批已录制和提交，完成前也不会发布页。
        VkResult Poll();
        bool HasInFlightWork() const { return static_cast<bool>(m_InFlight); }
        VkResult LastSubmitResult() const { return m_LastSubmitResult; }
        VkDeviceSize StagingAllocationBytes() const { return m_Stage.GetAllocationSize(); }
        VkDeviceSize AllocatedPageBytes() const { return m_AllocatedPageBytes->load(std::memory_order_acquire); }
        bool ReleaseScratch();

    private:
        bool PrepareScratch();
        std::shared_ptr<VansReflectionProbePageSampler> GetSampler(uint32_t mipCount);

        VansVKDevice& m_Device;
        VansVKCommandBuffer m_Command;
        VansVKBuffer m_Stage;
        VkFence m_Fence = VK_NULL_HANDLE;
        std::shared_ptr<VansReflectionProbeStreamPage> m_InFlight;
        VansQueueTimelinePoint m_Signal;
        VkResult m_LastSubmitResult = VK_SUCCESS;
        std::array<std::weak_ptr<VansReflectionProbePageSampler>, 11> m_Samplers;
        std::shared_ptr<std::atomic<VkDeviceSize>> m_AllocatedPageBytes =
            std::make_shared<std::atomic<VkDeviceSize>>(0);
    };
}
