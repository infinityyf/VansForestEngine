#include "../../Util/VansProfiler.h"

#if VANS_PROFILER_ENABLED

#include "../../Util/VansProfilerInternal.h"
#include "../../Util/VansLog.h"
#include "VansVKDevice.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"

#include <algorithm>
#include <cstring>

Vans::VansGpuProfiler& Vans::VansGpuProfiler::Get()
{
    static VansGpuProfiler profiler;
    return profiler;
}

void Vans::VansGpuProfiler::Init(
    void* device,
    void* physDevice,
    uint32_t graphicsQueueFamily,
    uint32_t computeQueueFamily,
    bool hostQueryResetEnabled,
    bool calibratedTimestampsEnabled,
    void* instance)
{
    Destroy();

    if (!hostQueryResetEnabled)
    {
        VANS_LOG_WARN("[Profiler] GPU timestamp capture unavailable: hostQueryReset is not enabled.");
        return;
    }

    const VkDevice vkDevice = static_cast<VkDevice>(device);
    const VkPhysicalDevice vkPhysicalDevice = static_cast<VkPhysicalDevice>(physDevice);
    if (vkDevice == VK_NULL_HANDLE || vkPhysicalDevice == VK_NULL_HANDLE)
        return;

    m_Device = device;
    m_TimestampPeriodUs =
        VansGraphics::VansVKDevice::GetTimestampPeriodMs(vkPhysicalDevice) * 1000.0;
    m_CalibratedTimestampsEnabled = calibratedTimestampsEnabled;
    m_ClockId = VansCpuProfiler::AllocateIdentity();
    if (calibratedTimestampsEnabled && instance)
    {
        auto getDomains = reinterpret_cast<PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsKHR>(
            VansGraphics::vkGetInstanceProcAddr(static_cast<VkInstance>(instance), "vkGetPhysicalDeviceCalibrateableTimeDomainsKHR"));
        if (!getDomains) getDomains = reinterpret_cast<PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsKHR>(
            VansGraphics::vkGetInstanceProcAddr(static_cast<VkInstance>(instance), "vkGetPhysicalDeviceCalibrateableTimeDomainsEXT"));
        uint32_t count = 0;
        VkTimeDomainKHR domains[16]{};
        if (getDomains && getDomains(vkPhysicalDevice, &count, nullptr) == VK_SUCCESS && count <= std::size(domains))
        {
            if (getDomains(vkPhysicalDevice, &count, domains) == VK_SUCCESS &&
                std::find(domains, domains + count, VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR) != domains + count)
            {
                auto getTimestamps = VansGraphics::vkGetDeviceProcAddr(vkDevice, "vkGetCalibratedTimestampsKHR");
                if (!getTimestamps) getTimestamps = VansGraphics::vkGetDeviceProcAddr(vkDevice, "vkGetCalibratedTimestampsEXT");
                m_GetCalibratedTimestamps = reinterpret_cast<void*>(getTimestamps);
            }
        }
    }

    const uint32_t queueFamilies[LANE_COUNT] = {
        graphicsQueueFamily,
        computeQueueFamily == VK_QUEUE_FAMILY_IGNORED
            ? graphicsQueueFamily
            : computeQueueFamily
    };

    VkQueryPoolCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    createInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
    createInfo.queryCount = QUERY_COUNT;

    for (uint32_t lane = 0u; lane < LANE_COUNT; ++lane)
    {
        m_TimestampValidBits[lane] =
            VansGraphics::VansVKDevice::GetQueueFamilyTimestampValidBits(
                vkPhysicalDevice,
                queueFamilies[lane]);
        m_LaneSupported[lane] = m_TimestampValidBits[lane] != 0u;
        if (!m_LaneSupported[lane])
            continue;

        for (uint32_t frameSlot = 0u; frameSlot < FRAME_SLOT_COUNT; ++frameSlot)
        {
            VkQueryPool pool = VK_NULL_HANDLE;
            if (!VansGraphics::VansVKDevice::CreateQueryPool(vkDevice, createInfo, pool))
            {
                VANS_LOG_WARN("[Profiler] Failed to create GPU timestamp query pool.");
                Destroy();
                return;
            }
            m_Pools[lane][frameSlot] = pool;
        }
    }
}

void Vans::VansGpuProfiler::Destroy()
{
    for (const auto& frame : m_FrameSlots)
        if (frame.state == FrameSlotState::Pending || frame.state == FrameSlotState::Recording)
            SubmitDroppedFrame(frame.frameIndex, frame.droppedEvents);
    if (m_Device != nullptr)
    {
        const VkDevice vkDevice = static_cast<VkDevice>(m_Device);
        for (uint32_t lane = 0u; lane < LANE_COUNT; ++lane)
        {
            for (uint32_t frameSlot = 0u; frameSlot < FRAME_SLOT_COUNT; ++frameSlot)
            {
                VkQueryPool pool = static_cast<VkQueryPool>(m_Pools[lane][frameSlot]);
                if (pool != VK_NULL_HANDLE)
                    VansGraphics::VansVKDevice::DestroyQueryPool(vkDevice, pool);
                m_Pools[lane][frameSlot] = nullptr;
            }
        }
    }

    m_Device = nullptr;
    m_TimestampPeriodUs = 0.0;
    m_CalibratedTimestampsEnabled = false;
    m_GetCalibratedTimestamps = nullptr;
    m_CalibrationHostNs = m_LastCalibrationAttemptNs = 0;
    m_CalibrationDeviceTicks = m_CalibrationDeviationNs = 0;
    m_ActiveFrameSlot = INVALID_SLOT;
    std::memset(m_TimestampValidBits, 0, sizeof(m_TimestampValidBits));
    std::memset(m_LaneSupported, 0, sizeof(m_LaneSupported));
    for (FrameSlot& slot : m_FrameSlots)
        slot = FrameSlot{};
}

bool Vans::VansGpuProfiler::IsInitialized() const
{
    return m_Device != nullptr &&
        (m_Pools[0][0] != nullptr || m_Pools[1][0] != nullptr);
}

bool Vans::VansGpuProfiler::IsFrameCaptureActive() const
{
    return m_ActiveFrameSlot < FRAME_SLOT_COUNT;
}

void Vans::VansGpuProfiler::SubmitDroppedFrame(uint64_t frameIndex, uint32_t droppedEvents, VansProfileGpuStatus status)
{
    VansGpuResolvedFrame result{};
    result.frameIndex = frameIndex;
    result.droppedEvents = std::max<uint32_t>(1u, droppedEvents);
    result.overflow = true;
    result.status = status;
    VansProfiler::Get().SubmitGpuFrame(result);
}

void Vans::VansGpuProfiler::BeginFrame(uint64_t frameIndex)
{
    m_ActiveFrameSlot = INVALID_SLOT;
    if (frameIndex == VansCpuProfiler::INVALID_FRAME_INDEX)
        return;
    if (!IsInitialized())
    {
        VansGpuResolvedFrame result; result.frameIndex = frameIndex; result.status = VansProfileGpuStatus::Unavailable;
        VansProfiler::Get().SubmitGpuFrame(result);
        return;
    }
    Calibrate();

    for (uint32_t frameSlot = 0u; frameSlot < FRAME_SLOT_COUNT; ++frameSlot)
    {
        if (m_FrameSlots[frameSlot].state != FrameSlotState::Free)
            continue;

        // 复用前在 host 上清除旧 availability；GPU 上尚未执行的 reset 会让
        // 非阻塞查询误读上次时间戳。Free 只来自未使用槽或最终提交已退役的槽。
        for (uint32_t lane = 0; lane < LANE_COUNT; ++lane)
            if (m_LaneSupported[lane])
                VansGraphics::VansVKDevice::ResetQueryPool(static_cast<VkDevice>(m_Device),
                    static_cast<VkQueryPool>(m_Pools[lane][frameSlot]), 0, QUERY_COUNT);
        m_FrameSlots[frameSlot] = FrameSlot{};
        m_FrameSlots[frameSlot].state = FrameSlotState::Recording;
        m_FrameSlots[frameSlot].frameIndex = frameIndex;
        auto& frame = m_FrameSlots[frameSlot];
        frame.captureId = VansCpuProfiler::Get().GetFrameCaptureId(frameIndex);
        frame.recordingStartNs = VansCpuProfiler::NowNs();
        frame.calibrationHostNs = m_CalibrationHostNs;
        frame.calibrationDeviceTicks = m_CalibrationDeviceTicks;
        frame.calibrationDeviationNs = m_CalibrationDeviationNs;
        frame.calibrationValid = m_CalibrationHostNs != 0;
        frame.localClockId[0] = VansCpuProfiler::AllocateIdentity();
        frame.localClockId[1] = m_CalibratedTimestampsEnabled ? frame.localClockId[0] : VansCpuProfiler::AllocateIdentity();
        m_ActiveFrameSlot = frameSlot;
        return;
    }

    SubmitDroppedFrame(frameIndex);
}

void Vans::VansGpuProfiler::Calibrate()
{
    const auto now = VansCpuProfiler::NowNs();
    if (!m_GetCalibratedTimestamps || now - m_LastCalibrationAttemptNs < 250000000ll) return;
    VANS_PROFILE_SCOPE("Profiler::GpuCalibrate", ProfileCategory::Other);
    m_LastCalibrationAttemptNs = now;
    VkCalibratedTimestampInfoKHR infos[2]{};
    for (auto& info : infos) info.sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR;
    infos[0].timeDomain = VK_TIME_DOMAIN_DEVICE_KHR;
    infos[1].timeDomain = VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR;
    uint64_t values[2]{}, deviation = 0;
    const auto get = reinterpret_cast<PFN_vkGetCalibratedTimestampsKHR>(m_GetCalibratedTimestamps);
    // 校准不是 GPU wait；失败时拒绝 Host 关联，不能沿用一个失效的映射。
    m_CalibrationHostNs = 0;
    if (get(static_cast<VkDevice>(m_Device), 2, infos, values, &deviation) != VK_SUCCESS) return;
#ifdef _WIN32
    LARGE_INTEGER frequency{}; QueryPerformanceFrequency(&frequency);
    m_CalibrationHostNs = ProfilerDetail::HostTicksToNs(values[1], frequency.QuadPart);
    m_CalibrationDeviceTicks = values[0];
    m_CalibrationDeviationNs = deviation;
#endif
}

uint64_t Vans::VansGpuProfiler::GetRecordingFrameIndex() const
{
    return m_ActiveFrameSlot < FRAME_SLOT_COUNT
        ? m_FrameSlots[m_ActiveFrameSlot].frameIndex
        : VansCpuProfiler::INVALID_FRAME_INDEX;
}

void Vans::VansGpuProfiler::MarkSubmittedFrameRetired(uint64_t frameIndex)
{
    if (frameIndex == VansCpuProfiler::INVALID_FRAME_INDEX)
        return;
    for (FrameSlot& frame : m_FrameSlots)
    {
        if ((frame.state == FrameSlotState::Pending ||
             frame.state == FrameSlotState::Recording) &&
            frame.frameIndex == frameIndex)
        {
            frame.submissionRetired = true;
            return;
        }
    }
}

uint64_t Vans::VansGpuProfiler::TrackGraphicsPostSubmitWork(void* fence)
{
    if (m_ActiveFrameSlot >= FRAME_SLOT_COUNT)
        return VansCpuProfiler::INVALID_FRAME_INDEX;
    auto& frame = m_FrameSlots[m_ActiveFrameSlot];
    // The last fence on the graphics queue covers the earlier window transfers.
    frame.graphicsPostSubmitFence = fence;
    return frame.frameIndex;
}

void Vans::VansGpuProfiler::RetireGraphicsPostSubmitWork(uint64_t frameIndex, void* fence, bool completed)
{
    if (frameIndex == VansCpuProfiler::INVALID_FRAME_INDEX)
        return;
    for (auto& frame : m_FrameSlots)
    {
        if (frame.frameIndex != frameIndex || frame.graphicsPostSubmitFence != fence)
            continue;
        frame.graphicsPostSubmitFence = nullptr;
        if (!completed && frame.state == FrameSlotState::Pending)
        {
            SubmitDroppedFrame(frameIndex, frame.droppedEvents, VansProfileGpuStatus::Failed);
            frame.state = FrameSlotState::Retired;
        }
        return;
    }
}

void Vans::VansGpuProfiler::ReclaimDiscardedFramesAtDeviceIdle()
{
    for (FrameSlot& frame : m_FrameSlots)
        if (frame.state == FrameSlotState::Retired)
            frame = FrameSlot{};
}

void Vans::VansGpuProfiler::BeginQueue(void* cmd, VansGpuQueueLane lane)
{
    if (cmd == nullptr || m_ActiveFrameSlot >= FRAME_SLOT_COUNT)
        return;

    const uint32_t laneIndex = static_cast<uint32_t>(lane);
    if (laneIndex >= LANE_COUNT || !m_LaneSupported[laneIndex])
        return;

    FrameSlot& frame = m_FrameSlots[m_ActiveFrameSlot];
    if (frame.state != FrameSlotState::Recording || frame.laneBegun[laneIndex])
        return;

    const VkQueryPool pool = static_cast<VkQueryPool>(m_Pools[laneIndex][m_ActiveFrameSlot]);
    if (pool == VK_NULL_HANDLE)
        return;

    frame.laneBegun[laneIndex] = true;
}

bool Vans::VansGpuProfiler::Push(void* cmd, const char* name, VansGpuQueueLane lane)
{
    if (cmd == nullptr || m_ActiveFrameSlot >= FRAME_SLOT_COUNT)
        return false;

    const uint32_t laneIndex = static_cast<uint32_t>(lane);
    if (laneIndex >= LANE_COUNT || !m_LaneSupported[laneIndex])
        return false;

    FrameSlot& frame = m_FrameSlots[m_ActiveFrameSlot];
    if (frame.state != FrameSlotState::Recording || !frame.laneBegun[laneIndex])
        return false;

    const uint32_t scopeIndex = frame.scopeCount[laneIndex];
    const uint32_t stackDepth = frame.stackDepth[laneIndex];
    if (scopeIndex >= MAX_GPU_SCOPES ||
        stackDepth >= MAX_STACK_DEPTH ||
        frame.nextQuery[laneIndex] + 1u >= QUERY_COUNT)
    {
        frame.overflow = true;
        ++frame.droppedEvents;
        return false;
    }

    ScopeSlot& scope = frame.scopes[laneIndex][scopeIndex];
    Vans::ProfilerDetail::CopyText(scope.name, sizeof(scope.name), name);
    scope.beginQuery = frame.nextQuery[laneIndex]++;
    scope.endQuery = frame.nextQuery[laneIndex]++;
    scope.eventId = VansCpuProfiler::AllocateIdentity();
    scope.parentEventId = stackDepth > 0u
        ? frame.scopes[laneIndex][frame.scopeStack[laneIndex][stackDepth - 1u]].eventId
        : 0u;
    scope.depth = static_cast<uint16_t>(stackDepth);
    scope.closed = false;

    frame.scopeStack[laneIndex][stackDepth] = scopeIndex;
    frame.stackDepth[laneIndex] = stackDepth + 1u;
    frame.scopeCount[laneIndex] = scopeIndex + 1u;

    VansGraphics::VansVKDevice::CmdWriteTimestamp(
        static_cast<VkCommandBuffer>(cmd),
        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        static_cast<VkQueryPool>(m_Pools[laneIndex][m_ActiveFrameSlot]),
        scope.beginQuery);
    return true;
}

void Vans::VansGpuProfiler::Pop(void* cmd, VansGpuQueueLane lane)
{
    if (cmd == nullptr || m_ActiveFrameSlot >= FRAME_SLOT_COUNT)
        return;

    const uint32_t laneIndex = static_cast<uint32_t>(lane);
    if (laneIndex >= LANE_COUNT)
        return;

    FrameSlot& frame = m_FrameSlots[m_ActiveFrameSlot];
    if (frame.state != FrameSlotState::Recording || frame.stackDepth[laneIndex] == 0u)
        return;

    const uint32_t newDepth = frame.stackDepth[laneIndex] - 1u;
    frame.stackDepth[laneIndex] = newDepth;
    const uint32_t scopeIndex = frame.scopeStack[laneIndex][newDepth];
    ScopeSlot& scope = frame.scopes[laneIndex][scopeIndex];
    scope.closed = true;

    VansGraphics::VansVKDevice::CmdWriteTimestamp(
        static_cast<VkCommandBuffer>(cmd),
        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
        static_cast<VkQueryPool>(m_Pools[laneIndex][m_ActiveFrameSlot]),
        scope.endQuery);
}

bool Vans::VansGpuProfiler::TryResolveFrame(
    uint32_t frameSlotIndex,
    VansGpuResolvedFrame& result)
{
    FrameSlot& frame = m_FrameSlots[frameSlotIndex];
    if (frame.state != FrameSlotState::Pending || !frame.submissionRetired)
        return false;
    if (frame.graphicsPostSubmitFence && VansGraphics::vkGetFenceStatus(
        static_cast<VkDevice>(m_Device), static_cast<VkFence>(frame.graphicsPostSubmitFence)) != VK_SUCCESS)
        return false;

    // 查询池只属于 Init 时保存的设备；帧末不再接收外部类型擦除的句柄或句柄地址。
    const VkDevice vkDevice = static_cast<VkDevice>(m_Device);
    bool hasQueries = false;
    uint32_t commonValidBits = 64u;
    uint64_t referenceTimestamp = 0u;
    bool hasReference = false;

    for (uint32_t lane = 0u; lane < LANE_COUNT; ++lane)
    {
        const uint32_t queryCount = frame.nextQuery[lane];
        if (queryCount == 0u)
            continue;

        hasQueries = true;
        commonValidBits = std::min(commonValidBits, m_TimestampValidBits[lane]);
        const VkResult queryResult = VansGraphics::VansVKDevice::GetQueryPoolResults(
            vkDevice,
            static_cast<VkQueryPool>(m_Pools[lane][frameSlotIndex]),
            0u,
            queryCount,
            sizeof(QueryValue) * queryCount,
            m_QueryResults[lane],
            sizeof(QueryValue),
            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (queryResult != VK_SUCCESS && queryResult != VK_NOT_READY)
        {
            // 错误不能证明 GPU 已完成；隔离该槽直到既有设备卸载，禁止 host reset 复用。
            frame.state = FrameSlotState::Retired;
            result = VansGpuResolvedFrame{};
            result.frameIndex = frame.frameIndex;
            result.droppedEvents = std::max<uint32_t>(1u, frame.droppedEvents);
            result.overflow = true;
            result.status = VansProfileGpuStatus::Failed;
            return true;
        }

        for (uint32_t queryIndex = 0u; queryIndex < queryCount; ++queryIndex)
        {
            if (m_QueryResults[lane][queryIndex].available == 0u)
                return false;
        }

        if (!hasReference && frame.scopeCount[lane] > 0u)
        {
            referenceTimestamp =
                m_QueryResults[lane][frame.scopes[lane][0].beginQuery].value;
            hasReference = true;
        }
    }

    result = VansGpuResolvedFrame{};
    result.frameIndex = frame.frameIndex; result.captureId = frame.captureId;
    result.droppedEvents = frame.droppedEvents;
    result.overflow = frame.overflow;
    result.clockId = m_ClockId;
    result.calibrationMaxDeviationNs = frame.calibrationDeviationNs;
    result.calibrationDeviceTicks = frame.calibrationDeviceTicks; result.calibrationHostNs = frame.calibrationHostNs;
    result.calibrationAgeNs = frame.calibrationHostNs > 0
        ? static_cast<uint64_t>(std::max<int64_t>(0, VansCpuProfiler::NowNs() - frame.calibrationHostNs)) : UINT64_MAX;
    result.hostCorrelated = frame.calibrationValid && ProfilerDetail::CanCorrelateGpu(commonValidBits,
        m_TimestampPeriodUs * 1000.0, result.calibrationAgeNs, frame.calibrationDeviationNs);
    if (!hasQueries || !hasReference)
    { result.status = VansProfileGpuStatus::Unavailable; result.hostCorrelated = false; return true; }

    int64_t earliestTick = 0;
    bool hasEarliestTick = false;
    for (uint32_t lane = 0u; lane < LANE_COUNT; ++lane)
    {
        for (uint32_t scopeIndex = 0u; scopeIndex < frame.scopeCount[lane]; ++scopeIndex)
        {
            const ScopeSlot& scope = frame.scopes[lane][scopeIndex];
            if (!scope.closed)
                continue;
            const int64_t beginTick = Vans::ProfilerDetail::GpuTimestampDelta(
                m_QueryResults[lane][scope.beginQuery].value,
                referenceTimestamp,
                commonValidBits);
            if (!hasEarliestTick || beginTick < earliestTick)
            {
                earliestTick = beginTick;
                hasEarliestTick = true;
            }
        }
    }

    if (m_CalibratedTimestampsEnabled && hasEarliestTick &&
        commonValidBits != 0u && m_TimestampPeriodUs > 0.0)
    {
        uint64_t originTicks = referenceTimestamp + static_cast<uint64_t>(earliestTick);
        if (commonValidBits < 64u)
            originTicks &= (uint64_t{ 1 } << commonValidBits) - 1u;
        result.timelineOriginTicks = originTicks;
        result.timestampValidBits = commonValidBits;
        result.timestampPeriodUs = m_TimestampPeriodUs;
        result.timelineComparable = true;
    }

    if (result.hostCorrelated)
        result.timelineOriginUs = ProfilerDetail::GpuTimestampHostUs(result.timelineOriginTicks,
            frame.calibrationDeviceTicks, commonValidBits, m_TimestampPeriodUs, frame.calibrationHostNs);
    if (result.hostCorrelated)
    {
        const double uncertaintyUs = frame.calibrationDeviationNs / 1000.0;
        const double nowUs = VansCpuProfiler::NowNs() / 1000.0;
        if (result.timelineOriginUs + uncertaintyUs < frame.recordingStartNs / 1000.0 || result.timelineOriginUs > nowUs + uncertaintyUs)
            result.hostCorrelated = false;
        for (uint32_t lane = 0; lane < LANE_COUNT && result.hostCorrelated; ++lane)
            for (uint32_t query = 0; query < frame.nextQuery[lane]; ++query)
                if (ProfilerDetail::GpuTimestampHostUs(m_QueryResults[lane][query].value, frame.calibrationDeviceTicks,
                    commonValidBits, m_TimestampPeriodUs, frame.calibrationHostNs) > nowUs + uncertaintyUs) result.hostCorrelated = false;
        if (!result.hostCorrelated) result.timelineOriginUs = 0;
    }

    for (uint32_t lane = 0u; lane < LANE_COUNT; ++lane)
    {
        for (uint32_t scopeIndex = 0u; scopeIndex < frame.scopeCount[lane]; ++scopeIndex)
        {
            const ScopeSlot& scope = frame.scopes[lane][scopeIndex];
            if (!scope.closed)
            {
                ++result.droppedEvents;
                result.overflow = true;
                continue;
            }
            if (result.eventCount >= VansGpuResolvedFrame::MAX_EVENTS)
            {
                ++result.droppedEvents;
                result.overflow = true;
                continue;
            }

            ProfileEvent& event = result.events[result.eventCount++];
            event.eventId = scope.eventId;
            event.parentEventId = scope.parentEventId;
            event.trackId = lane + 1u;
            event.category = ProfileCategory::GPU;
            Vans::ProfilerDetail::CopyText(event.name, sizeof(event.name), scope.name);
            const int64_t beginTick = Vans::ProfilerDetail::GpuTimestampDelta(
                m_QueryResults[lane][scope.beginQuery].value,
                referenceTimestamp,
                commonValidBits);
            const int64_t endTick = Vans::ProfilerDetail::GpuTimestampDelta(
                m_QueryResults[lane][scope.endQuery].value,
                referenceTimestamp,
                commonValidBits);
            if (m_CalibratedTimestampsEnabled)
            {
                event.startUs = result.timelineOriginUs + static_cast<double>(beginTick - earliestTick) * m_TimestampPeriodUs;
                event.endUs = result.timelineOriginUs + static_cast<double>(endTick - earliestTick) * m_TimestampPeriodUs;
            }
            else
            {
                // 无扩展不能假设不同 queue 共用时钟，各 lane 单独从自身首 scope 投影。
                const auto laneReference = m_QueryResults[lane][frame.scopes[lane][0].beginQuery].value;
                event.startUs = static_cast<double>(ProfilerDetail::GpuTimestampDelta(
                    m_QueryResults[lane][scope.beginQuery].value, laneReference, m_TimestampValidBits[lane])) * m_TimestampPeriodUs;
                event.endUs = static_cast<double>(ProfilerDetail::GpuTimestampDelta(
                    m_QueryResults[lane][scope.endQuery].value, laneReference, m_TimestampValidBits[lane])) * m_TimestampPeriodUs;
            }
            if (!std::isfinite(event.startUs) || !std::isfinite(event.endUs) || event.endUs < event.startUs)
            { --result.eventCount; ++result.droppedEvents; result.overflow = true; continue; }
            event.timingUncertaintyNs = result.hostCorrelated ? frame.calibrationDeviationNs : 0;
            event.deviceStartTicks = m_QueryResults[lane][scope.beginQuery].value;
            event.deviceEndTicks = m_QueryResults[lane][scope.endQuery].value;
            event.logicalFrameIndex = frame.frameIndex; event.captureId = frame.captureId;
            event.clockDomain = result.hostCorrelated ? VansProfileClockDomain::Host : VansProfileClockDomain::GpuDevice;
            event.clockId = result.hostCorrelated ? 0 : frame.localClockId[lane];
            event.depth = scope.depth;
            event.flags = ProfileEventFlagGpu;
            result.durationUs = std::max(result.durationUs, event.endUs - result.timelineOriginUs);
            ++result.laneEventCount[lane];
        }
    }
    return true;
}

void Vans::VansGpuProfiler::PollPendingFrames()
{
    if (!IsInitialized())
        return;

    for (uint32_t frameSlot = 0u; frameSlot < FRAME_SLOT_COUNT; ++frameSlot)
    {
        if (m_FrameSlots[frameSlot].state != FrameSlotState::Pending)
            continue;

        VANS_PROFILE_SCOPE("Profiler::GpuResolve", ProfileCategory::Other);
        VansGpuResolvedFrame result{};
        if (!TryResolveFrame(frameSlot, result))
            continue;

        VansProfiler::Get().SubmitGpuFrame(result);
        if (m_FrameSlots[frameSlot].state != FrameSlotState::Retired)
            m_FrameSlots[frameSlot] = FrameSlot{};
    }
}

void Vans::VansGpuProfiler::EndFrame(bool submitted)
{
    if (m_ActiveFrameSlot < FRAME_SLOT_COUNT)
    {
        FrameSlot& frame = m_FrameSlots[m_ActiveFrameSlot];
        bool hasScopes = false;
        for (uint32_t lane = 0u; lane < LANE_COUNT; ++lane)
            hasScopes = hasScopes || frame.scopeCount[lane] != 0u;

        if (hasScopes)
        {
            if (submitted)
                frame.state = FrameSlotState::Pending;
            else
            {
                SubmitDroppedFrame(frame.frameIndex, frame.droppedEvents, VansProfileGpuStatus::Failed);
                // Partial submits may still reference this pool. Reclaim only at device idle.
                frame.state = FrameSlotState::Retired;
            }
        }
        else
        {
            VansGpuResolvedFrame result{};
            result.frameIndex = frame.frameIndex;
            result.status = submitted ? VansProfileGpuStatus::Unavailable : VansProfileGpuStatus::Failed;
            result.overflow = frame.overflow;
            result.droppedEvents = frame.droppedEvents;
            VansProfiler::Get().SubmitGpuFrame(result);
            frame = FrameSlot{};
        }
        m_ActiveFrameSlot = INVALID_SLOT;
    }

    PollPendingFrames();
}

Vans::VansGpuScopeQuery::VansGpuScopeQuery(
    void* cmd,
    const char* name,
    VansGpuQueueLane lane)
    : m_Cmd(cmd),
      m_Lane(lane)
{
    // 外部 GPU 工具始终能读取阶段名；时间戳查询仍由引擎采集开关控制。
    if (m_Cmd)
    {
        VkDebugUtilsLabelEXT label{VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT};
        label.pLabelName = name ? name : "GPU Scope";
        label.color[0] = lane == VansGpuQueueLane::Compute ? 0.35f : 0.20f;
        label.color[1] = 0.65f;
        label.color[2] = lane == VansGpuQueueLane::Compute ? 0.90f : 0.40f;
        label.color[3] = 1.0f;
        VansGraphics::VansVKDevice::CmdBeginDebugLabel(static_cast<VkCommandBuffer>(m_Cmd), label);
    }
    m_Active = VansGpuProfiler::Get().Push(cmd, name, lane);
}

Vans::VansGpuScopeQuery::~VansGpuScopeQuery()
{
    if (m_Active)
        VansGpuProfiler::Get().Pop(m_Cmd, m_Lane);
    if (m_Cmd)
        VansGraphics::VansVKDevice::CmdEndDebugLabel(static_cast<VkCommandBuffer>(m_Cmd));
}

#else
namespace Vans
{
VansGpuProfiler& VansGpuProfiler::Get() { static VansGpuProfiler value; return value; }
void VansGpuProfiler::Init(void*, void*, uint32_t, uint32_t, bool, bool, void*) {}
void VansGpuProfiler::Destroy() {}
void VansGpuProfiler::BeginFrame(uint64_t) {}
uint64_t VansGpuProfiler::GetRecordingFrameIndex() const { return VansCpuProfiler::INVALID_FRAME_INDEX; }
void VansGpuProfiler::MarkSubmittedFrameRetired(uint64_t) {}
uint64_t VansGpuProfiler::TrackGraphicsPostSubmitWork(void*) { return VansCpuProfiler::INVALID_FRAME_INDEX; }
void VansGpuProfiler::RetireGraphicsPostSubmitWork(uint64_t, void*, bool) {}
void VansGpuProfiler::ReclaimDiscardedFramesAtDeviceIdle() {}
void VansGpuProfiler::BeginQueue(void*, VansGpuQueueLane) {}
bool VansGpuProfiler::Push(void*, const char*, VansGpuQueueLane) { return false; }
void VansGpuProfiler::Pop(void*, VansGpuQueueLane) {}
void VansGpuProfiler::EndFrame(bool) {}
bool VansGpuProfiler::IsInitialized() const { return false; }
bool VansGpuProfiler::IsFrameCaptureActive() const { return false; }
VansGpuScopeQuery::VansGpuScopeQuery(void*, const char*, VansGpuQueueLane) {}
VansGpuScopeQuery::~VansGpuScopeQuery() = default;
}

#endif
