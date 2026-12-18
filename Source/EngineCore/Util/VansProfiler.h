#pragma once

#ifndef VANS_PROFILER_ENABLED
  #define VANS_PROFILER_ENABLED 1
#endif

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <mutex>
#include <map>
#include <string>
#include <string_view>
#include <vector>
#include <deque>
#include <memory>
#include <unordered_map>
#include <tuple>
#include <nlohmann/json_fwd.hpp>

namespace Vans
{
    enum class ProfileTrackType : uint8_t
    {
        CpuThread,
        GpuQueue,
        Marker
    };

    enum class ProfileCategory : uint8_t
    {
        Frame,
        Editor,
        Script,
        Physics,
        Animation,
        Particles,
        Audio,
        Video,
        RuntimeUI,
        RenderPrepare,
        CommandRecord,
        VulkanSubmit,
        GPU,
        JobSystem,
        Wait,
        IO,
        Other
    };

    constexpr const char* ProfileCategoryName(ProfileCategory category)
    {
        switch (category)
        {
        case ProfileCategory::Frame:         return "Frame";
        case ProfileCategory::Editor:        return "Editor";
        case ProfileCategory::Script:        return "Script";
        case ProfileCategory::Physics:       return "Physics";
        case ProfileCategory::Animation:     return "Animation";
        case ProfileCategory::Particles:     return "Particles";
        case ProfileCategory::Audio:         return "Audio";
        case ProfileCategory::Video:         return "Video";
        case ProfileCategory::RuntimeUI:     return "RuntimeUI";
        case ProfileCategory::RenderPrepare: return "RenderPrepare";
        case ProfileCategory::CommandRecord: return "CommandRecord";
        case ProfileCategory::VulkanSubmit:  return "VulkanSubmit";
        case ProfileCategory::GPU:           return "GPU";
        case ProfileCategory::JobSystem:     return "JobSystem";
        case ProfileCategory::Wait:          return "Wait";
        case ProfileCategory::IO:            return "IO";
        default:                            return "Other";
        }
    }

    enum ProfileEventFlags : uint16_t
    {
        ProfileEventFlagNone     = 0,
        ProfileEventFlagWait     = 1 << 0,
        ProfileEventFlagGpu      = 1 << 1,
        ProfileEventFlagOverflow = 1 << 2,
        ProfileEventFlagOpen     = 1 << 3,
        ProfileEventFlagTruncated = 1 << 4,
        ProfileEventFlagFlow     = 1 << 5
    };

    enum class VansProfileClockDomain : uint8_t { Host, GpuDevice };
    enum class VansProfileGpuStatus : uint8_t { NotRequested, Pending, Complete, Unavailable, Failed, Lost };
    enum class VansProfileGapReason : uint8_t { CpuEvents, CpuFrames, GpuResults, GpuQueries, HistoryEvicted, CaptureStopped, Threads };
    constexpr const char* GetProfileGpuStatusName(VansProfileGpuStatus status)
    {
        switch (status)
        {
        case VansProfileGpuStatus::Pending: return "Pending";
        case VansProfileGpuStatus::Complete: return "Complete";
        case VansProfileGpuStatus::Unavailable: return "Unavailable";
        case VansProfileGpuStatus::Failed: return "Failed";
        case VansProfileGpuStatus::Lost: return "Lost";
        default: return "NotRequested";
        }
    }
    constexpr const char* GetProfileGapReasonName(VansProfileGapReason reason)
    {
        switch (reason)
        {
        case VansProfileGapReason::CpuEvents: return "CpuEvents";
        case VansProfileGapReason::CpuFrames: return "CpuFrameMetadata";
        case VansProfileGapReason::GpuResults: return "GpuResultQueue";
        case VansProfileGapReason::GpuQueries: return "GpuQueries";
        case VansProfileGapReason::HistoryEvicted: return "HistoryEvicted";
        case VansProfileGapReason::CaptureStopped: return "CaptureStopped";
        default: return "ThreadCapacity";
        }
    }

    struct ProfileTrack
    {
        uint32_t         trackId         = 0;
        ProfileTrackType type            = ProfileTrackType::CpuThread;
        uint64_t         threadId        = 0; // Native Windows TID; process-local identity for ETW joins.
        char             name[48]        = {};
        uint32_t         color           = 0xffffffffu;
        uint32_t         firstEventIndex = 0;
        uint32_t         eventCount      = 0;
    };

    struct ProfileEvent
    {
        uint64_t        eventId       = 0;
        uint64_t        parentEventId = 0;
        uint64_t        logicalFrameIndex = UINT64_MAX;
        uint64_t        captureId     = 0;
        uint64_t        flowId        = 0;
        uint64_t        groupFlowId   = 0;
        uint64_t        clockId       = 0;
        uint64_t        timingUncertaintyNs = 0;
        uint64_t        deviceStartTicks = 0, deviceEndTicks = 0;
        uint32_t        trackId       = 0;
        VansProfileClockDomain clockDomain = VansProfileClockDomain::Host;
        ProfileCategory category      = ProfileCategory::Other;
        char            name[96]      = {};
        double          startUs       = 0.0;
        double          endUs         = 0.0;
        uint16_t        depth         = 0;
        uint16_t        flags         = ProfileEventFlagNone;
    };

    // 事件时间是所属时钟域的绝对微秒；Host 来自整数单调纳秒，GPU 原始 tick 另存。
    struct VansProfileFrameInfo
    {
        uint64_t     frameIndex         = 0;
        uint64_t     captureId          = 0;
        int64_t      frameStartNs       = 0;
        int64_t      frameEndNs         = 0;
        int64_t      nextFrameStartNs   = 0;
        int64_t      renderStartNs      = 0;
        int64_t      renderEndNs        = 0;
        int64_t      presentQueuedNs    = 0;
        uint32_t     presentCount       = 0;
        double       mainIntervalUs     = 0.0;
        double       presentIntervalUs  = 0.0;
        double       mainWorkUs    = 0.0;
        double       timelineDurationUs = 0.0;
        double       gpuDurationUs      = 0.0;
        uint64_t     gpuTimelineOriginTicks = 0;
        uint32_t     gpuTimestampValidBits = 0;
        double       gpuTimestampPeriodUs = 0.0;
        bool         gpuTimelineComparable = false;
        bool         cpuGpuTimelineCorrelated = false;
        uint64_t     gpuClockId = 0;
        uint64_t     gpuCalibrationMaxDeviationNs = 0;
        uint64_t     gpuCalibrationAgeNs = 0;
        uint64_t     gpuCalibrationDeviceTicks = 0;
        int64_t      gpuCalibrationHostNs = 0;
        double       gpuTimelineOriginUs = 0.0;
        VansProfileGpuStatus gpuStatus = VansProfileGpuStatus::NotRequested;
        uint32_t     droppedCpuEvents   = 0;
        uint32_t     droppedGpuEvents   = 0;
        bool         overflow           = false;
        // 可选窗口诊断的 CPU 身份；不属于 GPU buffer ABI。
        uint64_t     inputBackendSerial = 0;
        bool         inputBackendAvailable = false, inputBackendConflict = false;
    };

    struct ProfileFrame : VansProfileFrameInfo
    {
        static constexpr uint32_t MAX_TRACKS = 258;
        static constexpr uint32_t MAX_EVENTS = 8192;
        uint32_t     trackCount         = 0;
        uint32_t     eventCount         = 0;
        std::vector<ProfileTrack> tracks = std::vector<ProfileTrack>(MAX_TRACKS);
        std::vector<ProfileEvent> events = std::vector<ProfileEvent>(MAX_EVENTS);
    };

    struct VansProfileGap
    {
        VansProfileGapReason reason = VansProfileGapReason::CpuEvents;
        int64_t startNs = 0, endNs = 0;
        uint64_t firstFrame = UINT64_MAX, lastFrame = UINT64_MAX, count = 0;
    };

    struct VansProfileTrace
    {
        static constexpr size_t BYTE_LIMIT = 32u * 1024u * 1024u;
        static constexpr size_t EVENT_LIMIT = 131072u;
        static constexpr size_t FRAME_LIMIT = 512u;
        std::string sessionId;
        uint64_t revision = 0, evictedEvents = 0;
        uint64_t evictedGapRanges = 0;
        int64_t lossMetadataBeforeNs = 0;
        int64_t retainedStartNs = 0;
        std::deque<VansProfileFrameInfo> frames;
        std::deque<ProfileEvent> events;
        std::vector<ProfileTrack> tracks;
        std::deque<VansProfileGap> gaps;
        size_t GetStorageBytes() const;
    };

    struct VansProfileEventStatistics { double inclusiveUs = 0, selfUs = 0; uint32_t calls = 0; };
    struct VansProfileEventProjection { double begin = 0, end = 0; bool visible = false; };
    const ProfileTrack* FindProfileTrack(const ProfileFrame& frame, uint32_t trackId);
    // 显示过滤不能参与 Self 运算；同线程直接子区间先求并集。
    std::vector<VansProfileEventStatistics> ComputeProfileStatistics(
        const ProfileEvent* events, size_t count, double beginUs, double endUs);
    VansProfileEventProjection ProjectProfileEvent(double beginUs, double endUs,
        double viewBeginUs, double viewEndUs, double width);

    // 中性诊断输入身份；生产者提供实际应用的原始时间，
    // Profiler 不从 Present 或末尾 metadata 反推。
    enum class VansProfileInputPhase : uint8_t { Warmup, Settling, Measuring };
    struct VansProfileInputWindow
    {
        bool enabled = false;
        double beginSeconds = 0.0, endSeconds = 0.0;
    };
    struct VansProfileSubmittedInput
    {
        uint64_t profilerFrameIndex = UINT64_MAX, captureId = 0;
        uint64_t acceptedPacketId = 0, epoch = 0, sourceFingerprint = 0;
        double rawSeconds = 0.0;
        int64_t evaluatedAtHostNs = 0;
        VansProfileInputPhase phase = VansProfileInputPhase::Warmup;
        bool poseMatched = false;
    };

    // 仅用于显式启用的自动性能验收；保存紧凑统计，不复制完整事件帧。
    class VansProfileCapture
    {
    public:
        struct Settings
        {
            uint32_t windowFrames = 120;
            uint32_t stableWindows = 3;
            uint32_t measurementFrames = 120;
            double minimumWindowSeconds = 5.0;
            double relativeDrift = 0.10;
            double maximumP95Spread = 0.25;
            double maximumSpikeRatio = 3.0;
            double minimumMeasurementSeconds = 0.0;
            bool requireStableMeasurement = true;
        };
        enum class Phase { Settling, Measuring, Complete };
        struct Statistics
        {
            double minimum = 0.0, maximum = 0.0, mean = 0.0;
            double median = 0.0, p95 = 0.0, p99 = 0.0;
        };
        struct Sample
        {
            struct GpuQueueSpan
            {
                bool recorded = false;
                double firstUs = 0.0;
                double lastUs = 0.0;
            };
            uint64_t frameIndex = 0;
            double observedSeconds = 0.0, cpuUs = 0.0, gpuUs = 0.0;
            uint64_t gpuTimelineOriginTicks = 0;
            uint32_t gpuTimestampValidBits = 0;
            double gpuTimestampPeriodUs = 0.0;
            bool gpuTimelineComparable = false;
            std::array<GpuQueueSpan, 2> gpuQueueSpans;
            int64_t presentQueuedNs = 0;
            uint32_t presentCount = 0;
        };

        void Start(const Settings& settings, uint64_t firstFrameIndex);
        void Cancel();
        void BreakContinuity(uint64_t firstEligibleFrame);
        void Observe(const ProfileFrame& frame, double nowSeconds);
        void ConfigureInputWindow(const VansProfileInputWindow& options);
        void RecordSubmittedInput(const VansProfileSubmittedInput& input);
        bool IsActive() const { return m_Active; }
        Phase GetPhase() const { return m_Phase; }
        uint32_t GetStableWindows() const { return m_StableWindows; }
        uint64_t GetRestartCount() const { return m_Restarts; }
        uint64_t GetMissingFrames() const { return m_MissingFrames; }
        uint64_t GetNextFrameIndex() const { return m_HasLastFrame ? m_LastFrameIndex + 1 : m_FirstFrameIndex; }
        uint64_t GetDiscardedMeasurementSamples() const { return m_DiscardedMeasurementSamples; }
        const std::vector<Sample>& GetSamples() const { return m_Samples; }
        static bool WriteArtifact(const std::filesystem::path& path, std::string_view bytes, bool newline = true);
        bool DumpJson(const char* outputDir, const nlohmann::json* metadata = nullptr) const;
        static Statistics Summarize(std::vector<double> values);

    private:
        void Restart();
        bool WindowStable(const Statistics& cpu, const Statistics& gpu) const;
        void CollectGpuScopes(const ProfileFrame& frame);
        void CollectCpuScopes(const ProfileFrame& frame);
        void CollectInputWindow(const ProfileFrame& frame);
        bool DumpInputWindow(const char* outputDir) const;
        struct InputWindowRow
        {
            bool available = false, valid = false, backendAvailable = false, backendConflict = false;
            std::string issue;
            VansProfileSubmittedInput input;
            uint64_t backendSerial = 0;
            int64_t frameStartNs = 0, frameEndNs = 0;
        };
        VansProfileInputWindow m_InputWindow;
        std::unordered_map<uint64_t, VansProfileSubmittedInput> m_PendingInputs;
        std::vector<InputWindowRow> m_InputRows;
        std::array<std::unique_ptr<ProfileFrame>, 3> m_InputFrames;
        std::array<size_t, 3> m_InputFrameSamples{};
        bool m_InputRecordConflict = false;

        struct CpuScopeSamples
        {
            std::string trackName;
            bool wait = false;
            std::vector<double> inclusive, exclusive, calls;
        };
        struct CpuScopeKey
        {
            uint32_t trackId;
            ProfileCategory category;
            std::array<char, sizeof(ProfileEvent::name)> name;
            bool operator==(const CpuScopeKey& other) const
            {
                return trackId == other.trackId && category == other.category &&
                    std::string_view(name.data()) == other.name.data();
            }
        };
        struct CpuScopeKeyHash
        {
            size_t operator()(const CpuScopeKey& key) const
            {
                const auto nameHash = std::hash<std::string_view>{}(key.name.data());
                return nameHash ^ (static_cast<size_t>(key.trackId) * 131u + static_cast<size_t>(key.category));
            }
        };
        using CpuScopeMap = std::unordered_map<CpuScopeKey, CpuScopeSamples, CpuScopeKeyHash>;
        std::vector<const CpuScopeMap::value_type*> GetSortedCpuScopes() const;
        Settings m_Settings;
        bool m_Active = false;
        Phase m_Phase = Phase::Settling;
        uint64_t m_FirstFrameIndex = 0, m_LastFrameIndex = 0;
        bool m_HasLastFrame = false;
        double m_LastObservedSeconds = 0.0;
        uint64_t m_ObservedFrames = 0, m_MissingFrames = 0, m_InvalidFrames = 0;
        uint64_t m_Restarts = 0, m_RejectedWindows = 0, m_DiscardedMeasurementSamples = 0;
        uint64_t m_ContinuityBreaks = 0;
        uint32_t m_StableWindows = 0;
        Statistics m_BaselineCpu, m_BaselineGpu;
        std::vector<Sample> m_Window, m_Samples;
        std::map<std::string, std::vector<double>, std::less<>> m_GpuScopes;
        CpuScopeMap m_CpuScopes;
    };

    class VansCpuProfiler
    {
    public:
        static constexpr uint64_t INVALID_FRAME_INDEX = std::numeric_limits<uint64_t>::max();

        static VansCpuProfiler& Get();

        bool BeginFrame(uint64_t frameIndex, int64_t frameStartNs);
        void EndFrame(uint64_t frameIndex, int64_t frameEndNs);
        void MarkFrameHasRender(uint64_t frameIndex);
        void BindCurrentThreadToFrame(uint64_t frameIndex);
        void EndRenderFrame(uint64_t frameIndex);
        void RecordPresentQueued();
        void SetRecording(bool enabled);
        void DrainTrace(std::vector<ProfileEvent>& events, std::vector<ProfileTrack>& tracks, std::vector<VansProfileGap>& gaps);
        uint64_t GetBoundFrameIndex() const;
        uint64_t GetFrameCaptureId(uint64_t frameIndex);
        void RecordInputBackendSerial(uint64_t frameIndex, uint64_t serial);
        uint64_t GetCaptureId() const { return m_CaptureId.load(std::memory_order_acquire); }
        uint64_t GetFlowId() const;
        uint64_t GetGroupFlowId() const;
        void BindTraceContext(uint64_t frameIndex, uint64_t flowId, uint64_t groupFlowId = 0);
        void RecordFlow(const char* name, uint64_t flowId, uint64_t groupFlowId = 0);

        bool PeekReadyFrame(uint64_t& frameIndex) const;
        bool CollectReadyFrame(uint64_t frameIndex, VansProfileFrameInfo& frame);

        uint32_t RegisterCurrentThread(const char* name, uint32_t color = 0xff62c96bu);
        bool Push(const char* name, ProfileCategory category, uint16_t flags = ProfileEventFlagNone);
        void Pop();

    private:
        static constexpr uint32_t MAX_DEPTH = 64;
        static constexpr uint32_t MAX_CPU_THREADS = 256;
        static constexpr uint32_t FRAME_BUFFER_COUNT = 8;
        static constexpr size_t PENDING_EVENT_LIMIT = 32768u;
        struct ThreadBuffer
        {
            std::mutex mutex;
            ProfileTrack track;
            std::vector<ProfileEvent> events;
            ProfileEvent stack[MAX_DEPTH] = {};
            uint32_t depth = 0;
            std::atomic_bool exited{false};
            VansProfileGap lost;
        };
        struct ThreadContext
        {
            uint64_t ownerId = 0;
            uint64_t bindingOwnerId = 0, boundFrame = INVALID_FRAME_INDEX, flowId = 0, groupFlowId = 0;
            std::shared_ptr<ThreadBuffer> buffer;
            ~ThreadContext() { if (buffer) buffer->exited.store(true, std::memory_order_release); }
        };
        struct FrameBuffer
        {
            uint64_t frameIndex = INVALID_FRAME_INDEX;
            bool closed = false, renderPending = false;
            VansProfileFrameInfo info;
        };

        static ThreadContext& GetThreadContext();
        static uint64_t GetCurrentThreadIdValue();
        std::shared_ptr<ThreadBuffer> GetThreadBuffer();
        FrameBuffer* FindFrame(uint64_t frameIndex);
        void AppendEvent(ThreadBuffer& buffer, const ProfileEvent& event);

        std::array<FrameBuffer, FRAME_BUFFER_COUNT> m_FrameBuffers{};
        std::atomic<uint64_t> m_ActiveFrame{ INVALID_FRAME_INDEX };
        std::atomic_bool m_Recording{false};
        std::atomic<uint64_t> m_CaptureId{1};
        std::atomic<size_t> m_PendingEvents{0};
        const uint64_t m_OwnerId = AllocateIdentity();
        uint32_t m_NextTrackId = 1;
        mutable std::mutex m_FrameMutex;
        std::mutex m_TrackMutex;
        std::vector<std::shared_ptr<ThreadBuffer>> m_Threads;
        std::vector<VansProfileGap> m_Gaps;
        int64_t m_LastFrameStartNs = 0, m_LastPresentNs = 0;
        uint64_t m_LastPresentFrame = INVALID_FRAME_INDEX;
        uint64_t m_LastPresentCapture = 0;
        uint32_t m_LastPresentCount = 0;
    public:
        static uint64_t AllocateIdentity();
        static int64_t NowNs();
    };

    struct VansProfileTaskContext { uint64_t frameIndex = UINT64_MAX, flowId = 0, groupFlowId = 0; };
    VansProfileTaskContext CaptureProfileTask(uint64_t groupFlowId = 0);
    class VansProfileTaskScope
    {
    public:
        explicit VansProfileTaskScope(const VansProfileTaskContext& context,
            const char* name = "JobSystem::Execute", bool wait = false);
        ~VansProfileTaskScope();
        VansProfileTaskScope(const VansProfileTaskScope&) = delete;
        VansProfileTaskScope& operator=(const VansProfileTaskScope&) = delete;
    private:
        uint64_t m_PreviousFrame = UINT64_MAX, m_PreviousFlow = 0, m_PreviousGroupFlow = 0;
        bool m_Active = false;
        bool m_Bound = false;
    };

    struct VansCpuScopeTimer
    {
        explicit VansCpuScopeTimer(
            const char* name,
            ProfileCategory category = ProfileCategory::Other,
            uint16_t flags = ProfileEventFlagNone);
        ~VansCpuScopeTimer();
        VansCpuScopeTimer(const VansCpuScopeTimer&) = delete;
        VansCpuScopeTimer& operator=(const VansCpuScopeTimer&) = delete;

    private:
        bool m_Active = false;
    };

    enum class VansGpuQueueLane : uint8_t
    {
        Graphics = 0,
        Compute = 1
    };

    struct VansGpuResolvedFrame
    {
        static constexpr uint32_t MAX_EVENTS = 256;

        uint64_t frameIndex = VansCpuProfiler::INVALID_FRAME_INDEX;
        uint64_t captureId = 0;
        uint32_t eventCount = 0;
        uint32_t laneEventCount[2] = {};
        uint32_t droppedEvents = 0;
        double durationUs = 0.0;
        uint64_t timelineOriginTicks = 0;
        uint32_t timestampValidBits = 0;
        double timestampPeriodUs = 0.0;
        bool timelineComparable = false;
        bool hostCorrelated = false;
        uint64_t clockId = 0;
        uint64_t calibrationMaxDeviationNs = 0, calibrationAgeNs = 0;
        uint64_t calibrationDeviceTicks = 0;
        int64_t calibrationHostNs = 0;
        double timelineOriginUs = 0.0;
        VansProfileGpuStatus status = VansProfileGpuStatus::Complete;
        bool overflow = false;
        ProfileEvent events[MAX_EVENTS] = {};
    };

    class VansGpuProfiler
    {
    public:
        static VansGpuProfiler& Get();

        void Init(
            void* device,
            void* physDevice,
            uint32_t graphicsQueueFamily,
            uint32_t computeQueueFamily,
            bool hostQueryResetEnabled,
            bool calibratedTimestampsEnabled,
            void* instance);
        void Destroy();

        void BeginFrame(uint64_t frameIndex);
        uint64_t GetRecordingFrameIndex() const;
        void MarkSubmittedFrameRetired(uint64_t frameIndex);
        uint64_t TrackGraphicsPostSubmitWork(void* fence);
        void RetireGraphicsPostSubmitWork(uint64_t frameIndex, void* fence, bool completed = true);
        void ReclaimDiscardedFramesAtDeviceIdle();
        void BeginQueue(void* cmd, VansGpuQueueLane lane);
        bool Push(void* cmd, const char* name, VansGpuQueueLane lane = VansGpuQueueLane::Graphics);
        void Pop(void* cmd, VansGpuQueueLane lane = VansGpuQueueLane::Graphics);
        void EndFrame(bool submitted);

        bool IsInitialized() const;
        bool IsFrameCaptureActive() const;

    private:
        static constexpr uint32_t MAX_GPU_SCOPES = 128;
        static constexpr uint32_t QUERIES_PER_SCOPE = 2;
        static constexpr uint32_t QUERY_COUNT = MAX_GPU_SCOPES * QUERIES_PER_SCOPE;
        static constexpr uint32_t FRAME_SLOT_COUNT = 8;
        static constexpr uint32_t LANE_COUNT = 2;
        static constexpr uint32_t MAX_STACK_DEPTH = 64;
        static constexpr uint32_t INVALID_SLOT = std::numeric_limits<uint32_t>::max();

        enum class FrameSlotState : uint8_t
        {
            Free,
            Recording,
            Pending,
            Retired
        };

        struct ScopeSlot
        {
            char     name[96] = {};
            uint32_t beginQuery = 0;
            uint32_t endQuery = 0;
            uint64_t eventId = 0;
            uint64_t parentEventId = 0;
            uint16_t depth = 0;
            bool     closed = false;
        };

        struct FrameSlot
        {
            FrameSlotState state = FrameSlotState::Free;
            uint64_t frameIndex = VansCpuProfiler::INVALID_FRAME_INDEX;
            uint64_t captureId = 0;
            int64_t recordingStartNs = 0;
            uint64_t calibrationDeviceTicks = 0;
            int64_t calibrationHostNs = 0;
            uint64_t calibrationDeviationNs = 0;
            bool calibrationValid = false;
            uint64_t localClockId[2] = {};
            bool submissionRetired = false;
            void* graphicsPostSubmitFence = nullptr;
            bool laneBegun[LANE_COUNT] = {};
            bool overflow = false;
            uint32_t droppedEvents = 0;
            uint32_t scopeCount[LANE_COUNT] = {};
            uint32_t nextQuery[LANE_COUNT] = {};
            uint32_t stackDepth[LANE_COUNT] = {};
            uint32_t scopeStack[LANE_COUNT][MAX_STACK_DEPTH] = {};
            ScopeSlot scopes[LANE_COUNT][MAX_GPU_SCOPES] = {};
        };

        struct QueryValue
        {
            uint64_t value = 0;
            uint64_t available = 0;
        };

        void PollPendingFrames();
        bool TryResolveFrame(uint32_t frameSlotIndex, VansGpuResolvedFrame& result);
        void SubmitDroppedFrame(uint64_t frameIndex, uint32_t droppedEvents = 0, VansProfileGpuStatus status = VansProfileGpuStatus::Lost);
        void Calibrate();

        void* m_Device = nullptr;
        double m_TimestampPeriodUs = 0.0;
        bool m_CalibratedTimestampsEnabled = false;
        void* m_GetCalibratedTimestamps = nullptr;
        uint64_t m_ClockId = 0, m_CalibrationDeviceTicks = 0, m_CalibrationDeviationNs = 0;
        int64_t m_CalibrationHostNs = 0, m_LastCalibrationAttemptNs = 0;
        uint32_t m_TimestampValidBits[LANE_COUNT] = {};
        bool m_LaneSupported[LANE_COUNT] = {};
        void* m_Pools[LANE_COUNT][FRAME_SLOT_COUNT] = {};
        FrameSlot m_FrameSlots[FRAME_SLOT_COUNT] = {};
        QueryValue m_QueryResults[LANE_COUNT][QUERY_COUNT] = {};
        uint32_t m_ActiveFrameSlot = INVALID_SLOT;
    };

    struct VansGpuScopeQuery
    {
        void* m_Cmd = nullptr;
        bool  m_Active = false;
        VansGpuQueueLane m_Lane = VansGpuQueueLane::Graphics;

        explicit VansGpuScopeQuery(
            void* cmd,
            const char* name,
            VansGpuQueueLane lane = VansGpuQueueLane::Graphics);
        ~VansGpuScopeQuery();
        VansGpuScopeQuery(const VansGpuScopeQuery&) = delete;
        VansGpuScopeQuery& operator=(const VansGpuScopeQuery&) = delete;
    };

    class VansProfiler
    {
    public:
        static constexpr uint64_t INVALID_FRAME_INDEX = VansCpuProfiler::INVALID_FRAME_INDEX;

        static VansProfiler& Get();

        void BeginFrame();
        void EndFrame();
        void MarkCurrentFrameHasRender();
        uint64_t GetActiveFrameIndex() const;

        void BeginRenderFrame(uint64_t frameIndex);
        void EndRenderFrame(uint64_t frameIndex, bool submitted);
        void RecordPresentQueued();
        void FlushPresentIntervals();
        void ConfigureInputWindow(const VansProfileInputWindow& options);
        void RecordSubmittedInput(const VansProfileSubmittedInput& input);
        void RecordInputBackendSerial(uint64_t serial);
        void SubmitGpuFrame(const VansGpuResolvedFrame& frame);

        void SetCaptureEnabled(bool enabled);
        bool IsCaptureEnabled() const;
        void SetPaused(bool paused);
        bool IsPaused() const;

        void RegisterCurrentThread(const char* name, uint32_t color = 0xff62c96bu);
        const ProfileFrame& GetTimeline() const;
        const ProfileFrame& GetLatestGpuTimeline() const;
        const VansProfileTrace& GetTrace() const { return m_Trace; }
        void BuildFrameSnapshot(uint64_t frameIndex, ProfileFrame& output) const;
        void BuildWindowSnapshot(double beginUs, double endUs, ProfileFrame& output) const;
        void DumpTraceJson(const char* outputDir = nullptr) const;
        void PrintTimeline() const;
        void DumpFrameJson(const char* outputDir = nullptr, uint64_t frameIndex = INVALID_FRAME_INDEX) const;
        void StartStableCapture(const VansProfileCapture::Settings& settings);
        void CancelStableCapture();
        const VansProfileCapture& GetStableCapture() const { return m_StableCapture; }

    private:
        static constexpr uint32_t GPU_RESULT_QUEUE_COUNT = 16;

        void ProcessCompletedFrames();
        bool TryPopGpuFrame(VansGpuResolvedFrame& frame);
        static void BuildTrackEventRanges(ProfileFrame& frame);
        void BuildCaptureSnapshot(const VansProfileFrameInfo& frame, ProfileFrame& output) const;
        const VansProfileFrameInfo* FindLatestCompletedFrame() const;
        void IngestEvent(const ProfileEvent& event);
        void AppendHistoryEvent(const ProfileEvent& event);
        void PopHistoryEvent();
        void AddGap(const VansProfileGap& gap);
        void TrimHistory();
        struct EventBlock
        {
            static constexpr size_t SIZE = 128;
            uint64_t firstFrame = UINT64_MAX, lastFrame = 0;
            double firstHostUs = std::numeric_limits<double>::infinity();
            double lastHostUs = -std::numeric_limits<double>::infinity();
            size_t openCount = 0;
            void IncludeClosed(const ProfileEvent& event);
            bool MayContainFrame(uint64_t frameIndex) const;
            bool MayIntersectHost(double beginUs, double endUs) const;
        };
        template<class SelectBlock, class VisitEvent>
        void VisitHistory(SelectBlock selectBlock, VisitEvent visitEvent) const;
        struct OpenTraceEvent
        {
            ProfileEvent* event;
            size_t block;
        };
        VansProfileTrace m_Trace;
        std::deque<EventBlock> m_EventBlocks;
        size_t m_FirstEvent = 0;
        std::unordered_map<uint64_t, OpenTraceEvent> m_OpenEvents;
        std::unique_ptr<ProfileFrame> m_CollectionFrame;
        mutable ProfileFrame m_PublishedFrame;
        mutable uint64_t m_PublishedRevision = UINT64_MAX;
        mutable std::unique_ptr<ProfileFrame> m_GpuPublishedFrame;
        mutable uint64_t m_GpuPublishedRevision = UINT64_MAX;
        std::vector<ProfileEvent> m_DrainedEvents;
        std::vector<ProfileTrack> m_DrainedTracks;
        std::vector<VansProfileGap> m_DrainedGaps;

        mutable std::mutex m_GpuResultMutex;
        std::array<VansGpuResolvedFrame, GPU_RESULT_QUEUE_COUNT> m_GpuResultQueue{};
        uint32_t m_GpuResultHead = 0;
        uint32_t m_GpuResultCount = 0;
        std::deque<VansProfileGap> m_GpuResultGaps;

        uint64_t m_NextFrameIndex = 0;
        std::atomic<uint64_t> m_ActiveFrameIndex{ INVALID_FRAME_INDEX };
        std::atomic_bool m_CaptureRequested{ false };
        std::atomic_bool m_Paused{ false };
        std::atomic_bool m_HasPendingData{false};
        int64_t m_CaptureStoppedNs = 0;
        VansProfileCapture m_StableCapture;
        VansProfileInputWindow m_InputWindow;
        std::atomic_bool m_InputWindowEnabled{false};
    };

    class VansProfilerFrameScope
    {
    public:
        explicit VansProfilerFrameScope(bool frameActive);
        ~VansProfilerFrameScope();

        VansProfilerFrameScope(const VansProfilerFrameScope&) = delete;
        VansProfilerFrameScope& operator=(const VansProfilerFrameScope&) = delete;

    private:
        bool m_FrameActive = false;
    };
}

#if VANS_PROFILER_ENABLED
  #define VANS_PROFILE_CONCAT_IMPL(a, b) a##b
  #define VANS_PROFILE_CONCAT(a, b) VANS_PROFILE_CONCAT_IMPL(a, b)
  #define VANS_PROFILE_THREAD(name)       Vans::VansProfiler::Get().RegisterCurrentThread(name)
  #define VANS_PROFILE_SCOPE(name, cat)   Vans::VansCpuScopeTimer VANS_PROFILE_CONCAT(_vans_cpu_scope_, __LINE__)(name, cat)
  #define VANS_PROFILE_WAIT(name)         Vans::VansCpuScopeTimer VANS_PROFILE_CONCAT(_vans_cpu_wait_, __LINE__)(name, Vans::ProfileCategory::Wait, Vans::ProfileEventFlagWait)
  #define VANS_CPU_SCOPE(name)            Vans::VansCpuScopeTimer VANS_PROFILE_CONCAT(_vans_cpu_scope_, __LINE__)(name, Vans::ProfileCategory::Other)
  #define VANS_GPU_SCOPE(cmd, name)       Vans::VansGpuScopeQuery VANS_PROFILE_CONCAT(_vans_gpu_scope_, __LINE__)((void*)(cmd), name)
  #define VANS_GPU_SCOPE_LANE(cmd, name, lane) Vans::VansGpuScopeQuery VANS_PROFILE_CONCAT(_vans_gpu_scope_, __LINE__)((void*)(cmd), name, lane)
  #define VANS_PROFILER_PRINT()           Vans::VansProfiler::Get().PrintTimeline()
  #define VANS_PROFILER_DUMP_JSON()       Vans::VansProfiler::Get().DumpFrameJson()
#else
  #define VANS_PROFILE_THREAD(name)       /* no-op */
  #define VANS_PROFILE_SCOPE(name, cat)   /* no-op */
  #define VANS_PROFILE_WAIT(name)         /* no-op */
  #define VANS_CPU_SCOPE(name)            /* no-op */
  #define VANS_GPU_SCOPE(cmd, name)       /* no-op */
  #define VANS_GPU_SCOPE_LANE(cmd, name, lane) /* no-op */
  #define VANS_PROFILER_PRINT()           /* no-op */
  #define VANS_PROFILER_DUMP_JSON()       /* no-op */
#endif
