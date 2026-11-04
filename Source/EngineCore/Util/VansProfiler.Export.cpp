#include "VansProfiler.h"

#if VANS_PROFILER_ENABLED

#include "VansProfilerInternal.h"
#include "VansLog.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

using json = nlohmann::json;

namespace
{
    const char* TrackTypeName(Vans::ProfileTrackType type)
    {
        switch (type)
        {
        case Vans::ProfileTrackType::CpuThread: return "CpuThread";
        case Vans::ProfileTrackType::GpuQueue:  return "GpuQueue";
        case Vans::ProfileTrackType::Marker:    return "Marker";
        default:                                return "Unknown";
        }
    }
    json EventJson(const Vans::ProfileEvent& event)
    {
        return {{"eventId", event.eventId}, {"parentEventId", event.parentEventId},
            {"logicalFrameIndex", event.logicalFrameIndex == UINT64_MAX ? json(nullptr) : json(event.logicalFrameIndex)}, {"captureId", event.captureId},
            {"flowId", event.flowId}, {"groupFlowId", event.groupFlowId}, {"trackId", event.trackId},
            {"clockDomain", event.clockDomain == Vans::VansProfileClockDomain::Host ? "Host" : "GpuDevice"},
            {"clockId", event.clockId}, {"timingUncertaintyNs", event.timingUncertaintyNs},
            {"deviceStartTicks", event.deviceStartTicks}, {"deviceEndTicks", event.deviceEndTicks}, {"category", Vans::ProfileCategoryName(event.category)},
            {"name", event.name}, {"startUs", event.startUs}, {"endUs", event.endUs},
            {"durationUs", event.endUs - event.startUs}, {"depth", event.depth}, {"flags", event.flags}};
    }
    json FrameInfoJson(const Vans::VansProfileFrameInfo& frame)
    {
        return {{"frameIndex", frame.frameIndex}, {"captureId", frame.captureId},
            {"frameStartNs", frame.frameStartNs}, {"frameEndNs", frame.frameEndNs}, {"nextFrameStartNs", frame.nextFrameStartNs},
            {"renderStartNs", frame.renderStartNs}, {"renderEndNs", frame.renderEndNs},
            {"mainWorkUs", frame.frameStartNs && frame.frameEndNs >= frame.frameStartNs ? json(frame.mainWorkUs) : json(nullptr)}, {"previousMainBeginIntervalUs", frame.mainIntervalUs},
            {"presentQueuedNs", frame.presentQueuedNs}, {"presentCount", frame.presentCount}, {"presentEnqueueIntervalUs", frame.presentIntervalUs},
            {"gpuStatus", GetProfileGpuStatusName(frame.gpuStatus)},
            {"gpuDurationUs", frame.gpuStatus == Vans::VansProfileGpuStatus::Complete ? json(frame.gpuDurationUs) : json(nullptr)},
            {"recordedGpuScopeSpanUs", frame.gpuDurationUs > 0 ? json(frame.gpuDurationUs) : json(nullptr)}, {"gpuTimelineComparable", frame.gpuTimelineComparable},
            {"gpuTimelineOriginTicks", frame.gpuTimelineOriginTicks}, {"gpuTimestampValidBits", frame.gpuTimestampValidBits},
            {"gpuTimestampPeriodUs", frame.gpuTimestampPeriodUs}, {"gpuTimelineOriginUs", frame.gpuTimelineOriginUs},
            {"cpuGpuTimelineCorrelated", frame.cpuGpuTimelineCorrelated}, {"gpuClockId", frame.gpuClockId},
            {"gpuCalibrationDeviceTicks", frame.gpuCalibrationDeviceTicks}, {"gpuCalibrationHostNs", frame.gpuCalibrationHostNs},
            {"gpuCalibrationMaxDeviationNs", frame.gpuCalibrationMaxDeviationNs}, {"gpuCalibrationAgeNs", frame.gpuCalibrationAgeNs},
            {"droppedCpuEvents", frame.droppedCpuEvents}, {"droppedGpuEvents", frame.droppedGpuEvents}, {"overflow", frame.overflow}};
    }
    json TrackJson(const Vans::ProfileTrack& track)
    {
        return {{"trackId", track.trackId}, {"type", TrackTypeName(track.type)}, {"threadId", track.threadId},
            {"name", track.name}, {"color", track.color}, {"eventCount", track.eventCount}};
    }

}

bool Vans::VansProfileCapture::DumpJson(const char* outputDir) const
{
    if (!m_Active || outputDir == nullptr || *outputDir == '\0')
        return false;
    const auto statisticsJson = [](const Statistics& stats)
    {
        return json{ {"minimum", stats.minimum}, {"maximum", stats.maximum}, {"mean", stats.mean},
            {"median", stats.median}, {"p95", stats.p95}, {"p99", stats.p99} };
    };
    json report;
    report["accepted"] = m_Phase == Phase::Complete;
    report["phase"] = m_Phase == Phase::Complete ? "complete" : m_Phase == Phase::Measuring ? "measuring" : "settling";
    report["units"] = "microseconds";
    report["settings"] = { {"windowFrames", m_Settings.windowFrames}, {"stableWindows", m_Settings.stableWindows},
        {"measurementFrames", m_Settings.measurementFrames}, {"minimumWindowSeconds", m_Settings.minimumWindowSeconds},
        {"relativeDrift", m_Settings.relativeDrift}, {"maximumP95Spread", m_Settings.maximumP95Spread},
        {"maximumSpikeRatio", m_Settings.maximumSpikeRatio} };
    report["firstEligibleFrame"] = m_FirstFrameIndex;
    report["observedFrames"] = m_ObservedFrames;
    report["missingFrames"] = m_MissingFrames;
    report["invalidFrames"] = m_InvalidFrames;
    report["restarts"] = m_Restarts;
    report["captureContinuityBreaks"] = m_ContinuityBreaks;
    report["rejectedWindows"] = m_RejectedWindows;
    report["discardedMeasurementSamples"] = m_DiscardedMeasurementSamples;
    report["stableWindows"] = m_StableWindows;
    report["sampleCount"] = m_Samples.size();
    report["samples"] = json::array();
    std::vector<double> cpu, gpu;
    const auto queueSpanJson = [](const Sample::GpuQueueSpan& span) -> json
    {
        return span.recorded ? json{ {"firstUs", span.firstUs}, {"lastUs", span.lastUs} }
            : json(nullptr);
    };
    for (const Sample& sample : m_Samples)
    {
        report["samples"].push_back({ {"frameIndex", sample.frameIndex}, {"observedSeconds", sample.observedSeconds},
            {"presentQueuedNs", sample.presentQueuedNs}, {"presentCount", sample.presentCount},
            {"cpuUs", sample.cpuUs}, {"gpuUs", sample.gpuUs},
            {"gpuTimelineComparable", sample.gpuTimelineComparable},
            {"gpuTimelineOriginTicks", sample.gpuTimelineOriginTicks},
            {"gpuTimestampValidBits", sample.gpuTimestampValidBits},
            {"gpuTimestampPeriodUs", sample.gpuTimestampPeriodUs},
            {"gpuQueueSpansUs", { {"graphics", queueSpanJson(sample.gpuQueueSpans[0])},
                {"compute", queueSpanJson(sample.gpuQueueSpans[1])} }} });
        cpu.push_back(sample.cpuUs);
        gpu.push_back(sample.gpuUs);
    }
    report["gpuCrossFrameTiming"] = { {"comparable", false}, {"pairCount", 0} };
    bool comparable = m_Samples.size() > 1u;
    uint32_t commonValidBits = 64u;
    const double timestampPeriodUs = comparable ? m_Samples.front().gpuTimestampPeriodUs : 0.0;
    for (const Sample& sample : m_Samples)
    {
        comparable = comparable && sample.gpuTimelineComparable
            && sample.gpuTimestampValidBits != 0u
            && sample.gpuTimestampPeriodUs == timestampPeriodUs
            && std::isfinite(sample.gpuTimestampPeriodUs)
            && sample.gpuTimestampPeriodUs > 0.0;
        commonValidBits = std::min(commonValidBits, sample.gpuTimestampValidBits);
    }
    if (comparable)
    {
        std::vector<double> startIntervalsUs;
        std::vector<double> scopeEnvelopeGapsUs;
        startIntervalsUs.reserve(m_Samples.size() - 1u);
        scopeEnvelopeGapsUs.reserve(m_Samples.size() - 1u);
        for (size_t index = 1u; index < m_Samples.size(); ++index)
        {
            const Sample& previous = m_Samples[index - 1u];
            const Sample& next = m_Samples[index];
            const int64_t deltaTicks = Vans::ProfilerDetail::GpuTimestampDelta(
                next.gpuTimelineOriginTicks, previous.gpuTimelineOriginTicks, commonValidBits);
            const double intervalUs = static_cast<double>(deltaTicks) * timestampPeriodUs;
            if (next.frameIndex != previous.frameIndex + 1u || deltaTicks <= 0 ||
                !std::isfinite(intervalUs))
            {
                comparable = false;
                break;
            }
            startIntervalsUs.push_back(intervalUs);
            scopeEnvelopeGapsUs.push_back(intervalUs - previous.gpuUs);
        }
        if (comparable)
        {
            report["gpuCrossFrameTiming"] = {
                {"comparable", true},
                {"pairCount", startIntervalsUs.size()},
                {"startIntervalUs", statisticsJson(Summarize(std::move(startIntervalsUs)))},
                {"scopeEnvelopeGapUs", statisticsJson(Summarize(scopeEnvelopeGapsUs))},
                {"positiveGapPairs", std::count_if(scopeEnvelopeGapsUs.begin(), scopeEnvelopeGapsUs.end(),
                    [](double gapUs) { return gapUs > 0.0; })}
            };
        }
    }
    report["presentQueueTiming"] = { {"comparable", false}, {"pairCount", 0} };
    bool presentComparable = m_Samples.size() > 1u;
    std::vector<double> presentIntervalsUs;
    for (size_t index = 0; index < m_Samples.size(); ++index)
    {
        const Sample& sample = m_Samples[index];
        presentComparable = presentComparable && sample.presentCount == 1u && sample.presentQueuedNs > 0;
        if (index == 0u) continue;
        const Sample& previous = m_Samples[index - 1u];
        presentComparable = presentComparable && sample.frameIndex == previous.frameIndex + 1u
            && sample.presentQueuedNs > previous.presentQueuedNs;
        if (presentComparable)
            presentIntervalsUs.push_back(static_cast<double>(sample.presentQueuedNs - previous.presentQueuedNs) / 1000.0);
    }
    if (presentComparable)
    {
        const Statistics intervals = Summarize(presentIntervalsUs);
        report["presentQueueTiming"] = {
            {"comparable", true}, {"pairCount", presentIntervalsUs.size()},
            {"intervalUs", statisticsJson(intervals)}, {"renderedFramesPerSecond", 1000000.0 / intervals.mean}
        };
    }
    report["presentQueueTimingScope"] = "Cadence of successful native present enqueue completions for contiguous captured render frames, measured by the host monotonic clock. Not physical display timing or GPU scope duration; missing or multiple presents invalidate this metric.";
    report["mainWorkUs"] = statisticsJson(Summarize(std::move(cpu)));
    report["gpuTimestampSpanUs"] = statisticsJson(Summarize(std::move(gpu)));
    report["baselineMainWorkUs"] = statisticsJson(m_BaselineCpu);
    report["baselineGpuTimestampSpanUs"] = statisticsJson(m_BaselineGpu);
    report["gpuScopesUs"] = json::object();
    for (const auto& scope : m_GpuScopes)
        report["gpuScopesUs"][scope.first] = statisticsJson(Summarize(scope.second));
    report["cpuScopes"] = json::array();
    for (const auto& entry : m_CpuScopes)
    {
        const auto& scope = entry.second;
        report["cpuScopes"].push_back({ {"trackId", std::get<0>(entry.first)}, {"track", scope.trackName},
            {"name", std::get<2>(entry.first)}, {"category", ProfileCategoryName(std::get<1>(entry.first))}, {"wait", scope.wait},
            {"inclusiveUs", statisticsJson(Summarize(scope.inclusive))},
            {"exclusiveUs", statisticsJson(Summarize(scope.exclusive))},
            {"callsPerFrame", statisticsJson(Summarize(scope.calls))} });
    }
    report["scopeAccounting"] = "Same category/name scopes are summed per track per Main window; absent scopes contribute zero. CPU inclusive/self integrate intersections with the physical Main work window. Self excludes the union of direct child intersections on the same thread/domain. Calls count event instances intersecting each window; long scopes can contribute to multiple windows. Nested scopes and concurrent threads overlap; their sum is not frame time.";
    report["gpuCrossFrameTimingScope"] = "Comparable only when calibrated timestamps were enabled on the logical device for every contiguous sample. The gap subtracts the previous frame's recorded GPU scope envelope from the next frame's first recorded scope; it does not measure display cadence or account for GPU work outside recorded scopes.";
    report["acceptanceScope"] = "Timing stability only; verify scene, camera, DLSS initialization and background work separately before using this capture as a performance comparison.";
    try
    {
        std::filesystem::create_directories(outputDir);
        std::ofstream output(std::filesystem::path(outputDir) / "profile_capture.json");
        output << report.dump(2);
        output.close();
        return !output.fail();
    }
    catch (const std::exception& error)
    {
        VANS_LOG_ERROR("[Profiler] Capture report failed: " << error.what());
        return false;
    }
}

void Vans::VansProfiler::PrintTimeline() const
{
    const ProfileFrame& frame = GetTimeline();
    std::ostringstream stream;
    stream << std::fixed << std::setprecision(3);
    stream << "--- Frame " << frame.frameIndex
        << " main: " << (frame.mainWorkUs * 0.001) << " ms"
        << " GPU: " << (frame.gpuDurationUs * 0.001) << " ms"
        << " previous Main interval: " << frame.mainIntervalUs * .001 << " ms ---\n";

    for (uint32_t eventIndex = 0u; eventIndex < frame.eventCount; ++eventIndex)
    {
        const ProfileEvent& event = frame.events[eventIndex];
        for (uint16_t depth = 0u; depth < event.depth; ++depth)
            stream << "  ";
        stream << "[Track " << event.trackId << "] " << event.name
            << " start=" << event.startUs * 0.001
            << "ms dur=" << (event.endUs - event.startUs) * 0.001 << "ms\n";
    }
    VANS_LOG(stream.str());
}

void Vans::VansProfiler::DumpFrameJson(const char* outputDir, uint64_t frameIndex) const
{
    std::unique_ptr<ProfileFrame> selected;
    if (frameIndex != INVALID_FRAME_INDEX)
    {
        selected = std::make_unique<ProfileFrame>(); BuildFrameSnapshot(frameIndex, *selected);
        if (!selected->frameStartNs) return;
    }
    const ProfileFrame& frame = selected ? *selected : GetTimeline();
    json jsonFrame = FrameInfoJson(frame);
    jsonFrame["sessionId"] = m_Trace.sessionId;
    jsonFrame["cpuTimelineOrigin"] = "HostMonotonicAbsolute";
    jsonFrame["gpuTimelineOrigin"] = frame.cpuGpuTimelineCorrelated ? "CalibratedHostMonotonicAbsolute" : "IndependentDeviceDomain";
    jsonFrame["timestampUnits"] = "absolute microseconds within clockDomain/clockId";
    jsonFrame["timelineDurationUs"] = frame.timelineDurationUs;
    jsonFrame["tracks"] = json::array();
    for (uint32_t index = 0; index < frame.trackCount; ++index) jsonFrame["tracks"].push_back(TrackJson(frame.tracks[index]));
    jsonFrame["events"] = json::array();
    for (uint32_t index = 0; index < frame.eventCount; ++index) jsonFrame["events"].push_back(EventJson(frame.events[index]));
    const char* destinationDirectory = outputDir != nullptr ? outputDir : "LOG";
    try
    {
        std::filesystem::create_directories(destinationDirectory);
    }
    catch (...)
    {
    }

    std::ostringstream filename;
    filename << destinationDirectory << "/profiler_frame_"
        << std::setfill('0') << std::setw(6) << frame.frameIndex << ".json";
    std::ofstream output(filename.str());
    if (output.is_open())
        output << jsonFrame.dump(2);
}

void Vans::VansProfiler::DumpTraceJson(const char* outputDir) const
{
    const auto destination = std::filesystem::u8path(outputDir ? outputDir : "LOG");
    try
    {
        std::filesystem::create_directories(destination);
        std::ofstream output(destination / "profiler_trace.json", std::ios::binary | std::ios::trunc);
        if (!output) return;
        json metadata{{"sessionId", m_Trace.sessionId}, {"revision", m_Trace.revision}, {"exportedAtHostNs", VansCpuProfiler::NowNs()},
            {"timestampUnits", "absolute microseconds within clockDomain/clockId"},
            {"cpuMeasurement", "elapsed wall time; annotated waits are not OS context-switch states"},
            {"gpuMeasurement", "TOP/BOTTOM timestamp scope envelopes; not SM busy"},
            {"eventLimit", VansProfileTrace::EVENT_LIMIT}, {"byteLimit", VansProfileTrace::BYTE_LIMIT},
            {"storageBytes", m_Trace.GetStorageBytes()},
            {"storageAccounting", "payload plus conservative container/index allowance; not OS resident bytes"}, {"evictedEvents", m_Trace.evictedEvents},
            {"retainedStartNs", m_Trace.retainedStartNs}, {"evictedGapRanges", m_Trace.evictedGapRanges},
            {"lossMetadataBeforeNs", m_Trace.lossMetadataBeforeNs}};
        metadata["frames"] = json::array();
        for (const auto& frame : m_Trace.frames) metadata["frames"].push_back(FrameInfoJson(frame));
        metadata["tracks"] = json::array();
        for (const auto& track : m_Trace.tracks) metadata["tracks"].push_back(TrackJson(track));
        metadata["gaps"] = json::array();
        for (const auto& gap : m_Trace.gaps)
            metadata["gaps"].push_back({{"reason", GetProfileGapReasonName(gap.reason)},
                {"startNs", gap.startNs}, {"endNs", gap.endNs}, {"firstFrame", gap.firstFrame},
                {"lastFrame", gap.lastFrame}, {"count", gap.count}});
        // 逐事件输出，不构造第二份完整历史 JSON DOM；文件固定名覆盖，有事件/字节上限。
        auto prefix = metadata.dump(); prefix.pop_back();
        output << prefix << ",\"events\":[";
        bool first = true;
        for (const auto& event : m_Trace.events)
        {
            if (!first) output << ',';
            first = false; output << EventJson(event).dump();
        }
        output << "]}\n";
    }
    catch (const std::exception& error) { VANS_LOG_ERROR("[Profiler] Trace export failed: " << error.what()); }
}

#else
bool Vans::VansProfileCapture::DumpJson(const char*) const { return false; }
void Vans::VansProfiler::PrintTimeline() const {}
void Vans::VansProfiler::DumpFrameJson(const char*, uint64_t) const {}
void Vans::VansProfiler::DumpTraceJson(const char*) const {}

#endif
