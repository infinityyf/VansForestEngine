#pragma once

#include "VansTransparencyCaptureLayout.h"
#include "../VulkanCore/VansVKResourceLifetime.h"

#include <array>
#include <memory>
#include <vulkan/vulkan_core.h>

namespace VansGraphics
{
    class VansVKBuffer;
    class VansVKCommandBuffer;
    class VansVKDevice;
    struct VansDepthOfFieldParamsGPU;

    enum class VansTransparencyCaptureBuffer : std::uint32_t
    {
        Metadata,
        Keys,
        Records,
        Count
    };

    struct VansTransparencyScanDispatch
    {
        VansTransparencyScanParamsGPU parameters{};
        std::uint32_t groupCount = 0;
    };
    struct VansTransparencyScanPlan
    {
        // 32 位索引经 256 路分组最多四层 scan，加三轮向下传播。
        std::array<VansTransparencyScanDispatch, 8> passes{};
        std::uint32_t passCount = 0;
    };

    // GPU 存储的唯一 owner；三池只在同一 Graphics 队列按帧顺序复用。
    // 参数通过命令上传；调用方负责 RT 安全点、逐帧状态确认和提交依赖。
    class VansTransparencyCaptureResources final
    {
    public:
        static constexpr std::size_t BufferCount = static_cast<std::size_t>(VansTransparencyCaptureBuffer::Count);
        using FrameLeases = std::array<VansVKResourceLifetime::Lease, BufferCount + 1u>;

        VansTransparencyCaptureResources();
        ~VansTransparencyCaptureResources();
        VansTransparencyCaptureResources(const VansTransparencyCaptureResources&) = delete;
        VansTransparencyCaptureResources& operator=(const VansTransparencyCaptureResources&) = delete;

        bool ConfigureAtIdle(VansVKDevice& device, const VansTransparencyCaptureRequest& request,
            std::string& error);
        bool ConfigureMeasurementAtIdle(VansVKDevice& device,std::uint32_t width,std::uint32_t height,
            std::uint64_t budgetBytes,std::string& error);
        const VansTransparencyMeasurementLayout* GetMeasurementLayout() const;
        std::optional<VansTransparencyCaptureParamsGPU> GetMeasurementParameters() const;
        const VansVKBuffer* GetMeasurementBuffer() const;
        // 同一 Graphics 队列的测量与立即回读只持有一份工作区；调用方先等对应提交完成。
        bool RecordMeasurementBegin(std::uint32_t frameSlot,std::uint64_t frameNumber,std::uint32_t primitiveCount,VansVKCommandBuffer& command);
        bool RecordMeasurementReadback(VansVKCommandBuffer& command);
        bool ReadMeasurement(std::uint32_t frameSlot,std::uint64_t frameNumber,
            VansTransparencyCaptureMeasurement& measurement,std::string& error);
        // 只发布当前窗口页表，不改已捕获记录、计数、状态或前缀。
        bool RecordWindowPages(std::uint32_t frameSlot,const VansTransparencyWindowPages& window,
            VansVKCommandBuffer& command,std::string& error);
        std::optional<VansTransparencyMeasuredWindowParamsGPU> GetMeasuredWindowParameters(
            const VansTransparencyCaptureWindow& region, std::uint32_t maxGroupsX, std::uint32_t maxGroupsY,
            bool checkFullWindowBudget = false, bool packMeasuredRecords = false) const;
        void RecordMeasuredWindowSetup(VansVKCommandBuffer& command, VansTransparencyMeasuredWindowParamsGPU window,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet) const;
        void RecordMeasuredWindowSort(VansVKCommandBuffer& command, const VansTransparencyMeasuredWindowParamsGPU& window,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet) const;
        static void RecordStorageDependency(VansVKCommandBuffer& command);
        void ReleaseMeasurementAtIdle();
        void ShutdownAtIdle();
        std::optional<VansTransparencyCaptureRequest> GetRequest() const;
        const VansTransparencyCaptureLayout* GetLayout() const;
        std::uint32_t GetFrameSlotCount() const;
        const VansVKBuffer* GetBuffer(std::uint32_t frameSlot, VansTransparencyCaptureBuffer role) const;
        std::optional<FrameLeases> RetainFrameSlot(std::uint32_t frameSlot);
        std::optional<VansTransparencyCaptureParamsGPU> GetParameters(std::uint32_t mode, std::uint32_t rank = 0,
            std::uint32_t peelIndex = 0, std::uint32_t peelCount = 1) const;
        std::optional<VansTransparencyScanPlan> GetProtectedScanPlan() const;
        std::optional<VansTransparencyRainHeaderGPU> GetRainHeader(std::uint32_t firstToken,
            std::uint32_t subTexelPrecisionBits) const;
        const VansVKBuffer* GetFrameStatusReadback(std::uint32_t frameSlot) const;
        bool RecordBeginFrameStatus(std::uint32_t frameSlot, std::uint64_t frameNumber,
            VansVKCommandBuffer& command);
        bool RecordFrameStatusSnapshot(std::uint32_t frameSlot, VansVKCommandBuffer& command);
        bool RecordFrameStatus(std::uint32_t frameSlot, std::uint64_t frameNumber,
            VansVKCommandBuffer& command, bool includeAdmission = false);
        // Caller must have waited for this frame's actual submit fences.
        bool ReadFrameStatus(std::uint32_t frameSlot, std::uint64_t frameNumber,
            VansTransparencyFrameStatus& status, std::string& error);
        bool RecordRainParameters(std::uint32_t frameSlot, const VansTransparencyRainHeaderGPU& header,
            const VansDepthOfFieldParamsGPU& depthOfField, VansVKCommandBuffer& command);
        bool RecordClear(std::uint32_t frameSlot, VansVKCommandBuffer& command, bool packMeasuredRecords = false);
        bool RecordClearSuffix(std::uint32_t frameSlot, VansVKCommandBuffer& command, const std::vector<std::uint32_t>& pages);
        bool RecordClearSelectionKeys(std::uint32_t frameSlot, VansVKCommandBuffer& command);
        bool RecordBeginMediaQueries(std::uint32_t frameSlot, VansVKCommandBuffer& command);
        bool RecordHairLightingParameters(std::uint32_t frameSlot,const VansTransparencyCaptureWindow& region,
            VansVKCommandBuffer& command, bool preservePackedLayout = false);
        bool RecordCompactWindow(std::uint32_t slot, const VansTransparencyCaptureWindow& region,
            std::uint32_t mode, VansVKCommandBuffer& command);
        bool RestorePackedCaptureMode(std::uint32_t frameSlot, VansVKCommandBuffer& command);
        bool RecordParameters(std::uint32_t frameSlot, std::uint32_t mode,
            std::uint32_t rank, VansVKCommandBuffer& command, std::uint32_t peelIndex = 0,
            std::uint32_t peelCount = 1);

    private:
        bool RecordParameterValues(std::uint32_t frameSlot,const VansTransparencyCaptureParamsGPU& parameters,
            VansVKCommandBuffer& command, std::size_t offset = 0u,
            std::size_t bytes = sizeof(VansTransparencyCaptureParamsGPU));
        struct State;
        std::unique_ptr<State> m_State;
        struct MeasurementState;
        std::unique_ptr<MeasurementState> m_Measurement;
    };
}
