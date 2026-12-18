#include "VansProfiler.h"
#include <fstream>

bool Vans::VansProfileCapture::WriteArtifact(const std::filesystem::path& path, std::string_view bytes, bool newline)
{
    std::ofstream output(path, std::ios::binary);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (newline) output.put('\n');
    output.close();
    return !output.fail();
}

#if VANS_PROFILER_ENABLED

#include "VansProfilerInternal.h"
#include "VansLog.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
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

std::vector<const Vans::VansProfileCapture::CpuScopeMap::value_type*>
Vans::VansProfileCapture::GetSortedCpuScopes() const
{
    std::vector<const CpuScopeMap::value_type*> scopes;
    scopes.reserve(m_CpuScopes.size());
    for (const auto& entry : m_CpuScopes) scopes.push_back(&entry);
    const auto key = [](const CpuScopeKey& scope) {
        return std::make_tuple(scope.trackId, scope.category, std::string_view(scope.name.data()));
    };
    std::sort(scopes.begin(), scopes.end(), [&](const auto* a, const auto* b) { return key(a->first) < key(b->first); });
    return scopes;
}

bool Vans::VansProfileCapture::DumpJson(const char* outputDir, const nlohmann::json* metadata) const
{
    if (!m_Active || outputDir == nullptr || *outputDir == '\0')
        return false;
    const auto statisticsJson = [](const Statistics& stats)
    {
        return json{ {"minimum", stats.minimum}, {"maximum", stats.maximum}, {"mean", stats.mean},
            {"median", stats.median}, {"p95", stats.p95}, {"p99", stats.p99} };
    };
    json report;
    if (metadata)
        report["metadata"] = *metadata;
    report["accepted"] = m_Phase == Phase::Complete;
    report["phase"] = m_Phase == Phase::Complete ? "complete" : m_Phase == Phase::Measuring ? "measuring" : "settling";
    report["units"] = "microseconds";
    report["settings"] = { {"windowFrames", m_Settings.windowFrames}, {"stableWindows", m_Settings.stableWindows},
        {"measurementFrames", m_Settings.measurementFrames}, {"minimumWindowSeconds", m_Settings.minimumWindowSeconds},
        {"minimumMeasurementSeconds",m_Settings.minimumMeasurementSeconds},{"requireStableMeasurement",m_Settings.requireStableMeasurement},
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
    json series{{"units", "microseconds"}, {"frameIndices", json::array()},
        {"gpuScopesUs", json::object()}, {"cpuScopes", json::array()}};
    for (const auto& sample : m_Samples) series["frameIndices"].push_back(sample.frameIndex);
    for (const auto& scope : m_GpuScopes)
    {
        report["gpuScopesUs"][scope.first] = statisticsJson(Summarize(scope.second));
        series["gpuScopesUs"][scope.first] = scope.second;
    }
    report["cpuScopes"] = json::array();
    for (const auto* entry : GetSortedCpuScopes())
    {
        const auto& key = entry->first;
        const auto& scope = entry->second;
        report["cpuScopes"].push_back({ {"trackId", key.trackId}, {"track", scope.trackName},
            {"name", key.name.data()}, {"category", ProfileCategoryName(key.category)}, {"wait", scope.wait},
            {"inclusiveUs", statisticsJson(Summarize(scope.inclusive))},
            {"exclusiveUs", statisticsJson(Summarize(scope.exclusive))},
            {"callsPerFrame", statisticsJson(Summarize(scope.calls))} });
        series["cpuScopes"].push_back({ {"trackId", key.trackId}, {"track", scope.trackName},
            {"name", key.name.data()}, {"category", ProfileCategoryName(key.category)}, {"wait", scope.wait},
            {"inclusiveUs", scope.inclusive}, {"exclusiveUs", scope.exclusive}, {"callsPerFrame", scope.calls} });
    }
    report["scopeAccounting"] = "Same category/name scopes are summed per track per Main window; absent scopes contribute zero. CPU inclusive/self integrate intersections with the physical Main work window. Self excludes the union of direct child intersections on the same thread/domain. Calls count event instances intersecting each window; long scopes can contribute to multiple windows. Nested scopes and concurrent threads overlap; their sum is not frame time.";
    report["gpuCrossFrameTimingScope"] = "Comparable only when calibrated timestamps were enabled on the logical device for every contiguous sample. The gap subtracts the previous frame's recorded GPU scope envelope from the next frame's first recorded scope; it does not measure display cadence or account for GPU work outside recorded scopes.";
    if (m_Settings.stableWindows == 0)
        report["acceptanceScope"] = "Fixed-window diagnostic with contiguous valid frames. Timing spikes are retained when measurement stability is disabled.";
    else
        report["acceptanceScope"] = m_Settings.requireStableMeasurement
            ? "Timing stability only; verify scene, camera, DLSS initialization and background work separately before using this capture as a performance comparison."
            : "Contiguous elapsed route measurement after stable settling; scene, camera, rendering settings and FPS thresholds require independent acceptance.";
    try
    {
        std::filesystem::create_directories(outputDir);
        if (!m_Samples.empty())
        {
            // Scope series already collected for the aggregate report. Save them
            // after timing ends so rolling trace eviction cannot erase measured rows.
            constexpr auto fileName = "profile_frame_scopes.json";
            std::ofstream output(std::filesystem::path(outputDir) / fileName);
            output << series;
            output.close();
            if (output.fail()) return false;
            report["frameScopesFile"] = fileName;
        }
        std::ofstream output(std::filesystem::path(outputDir) / "profile_capture.json");
        output << report.dump(2);
        output.close();
        if (output.fail()) return false;
        return !m_InputWindow.enabled || DumpInputWindow(outputDir);
    }
    catch (const std::exception& error)
    {
        VANS_LOG_ERROR("[Profiler] Capture report failed: " << error.what());
        return false;
    }
}

bool Vans::VansProfileCapture::DumpInputWindow(const char* outputDir) const
{
    json issues = json::array();
    const auto issue = [&](const char* text) { if (issues.size() < 32) issues.push_back(text); };
    if (m_Phase != Phase::Complete) issue("original capture incomplete");
    if (m_DiscardedMeasurementSamples || m_ContinuityBreaks) issue("original measurement discarded or discontinuous");
    if (m_InputRecordConflict) issue("duplicate or overflowing submitted-input records");
    const bool aligned = m_InputRows.size() == m_Samples.size();
    if (!aligned) issue("submitted-input rows not sample-aligned");
    std::vector<size_t> selected;
    uint64_t missing = 0;
    bool haveContext = false;
    uint64_t epoch = 0, fingerprint = 0;
    double previousRaw = -1.0;
    for (size_t index = 0; index < m_InputRows.size(); ++index)
    {
        const auto& row = m_InputRows[index];
        if (!row.available) { ++missing; continue; }
        if (row.input.phase != VansProfileInputPhase::Measuring) continue;
        if (!haveContext)
        { haveContext = true; epoch = row.input.epoch; fingerprint = row.input.sourceFingerprint; }
        if (row.input.epoch != epoch || row.input.sourceFingerprint != fingerprint)
            issue("measurement input epoch or source changed");
        if (!std::isfinite(row.input.rawSeconds) || row.input.rawSeconds <= previousRaw)
            issue("raw applied input time is not strictly increasing");
        previousRaw = row.input.rawSeconds;
        if (row.input.rawSeconds >= m_InputWindow.beginSeconds && row.input.rawSeconds < m_InputWindow.endSeconds)
            selected.push_back(index);
    }
    if (missing) issue("some measured samples have no submitted input; window membership unknown");
    if (selected.empty()) issue("no actual submitted samples in requested raw window");
    bool vectorsAligned = aligned;
    for (const auto& entry : m_GpuScopes) vectorsAligned = vectorsAligned && entry.second.size() == m_Samples.size();
    for (const auto& entry : m_CpuScopes)
        vectorsAligned = vectorsAligned && entry.second.inclusive.size() == m_Samples.size() &&
            entry.second.exclusive.size() == m_Samples.size() && entry.second.calls.size() == m_Samples.size();
    if (!vectorsAligned) issue("existing scope vectors not sample-aligned");
    const auto phaseName = [](VansProfileInputPhase phase)
    { return phase == VansProfileInputPhase::Measuring ? "measuring" : phase == VansProfileInputPhase::Settling ? "settling" : "warmup"; };
    const auto rowJson = [&](size_t index)
    {
        const auto& row = m_InputRows[index]; const auto& sample = m_Samples[index];
        return json{{"sampleIndex", index}, {"profilerFrameIndex", sample.frameIndex},
            {"captureId", row.input.captureId}, {"available", row.available}, {"valid", row.valid}, {"issue", row.issue},
            {"rawRouteElapsedSeconds", row.input.rawSeconds}, {"phase", phaseName(row.input.phase)},
            {"routeEpoch", row.input.epoch}, {"routeSourceFnv1a64", row.input.sourceFingerprint},
            {"evaluatedAtProfilerHostNs", row.input.evaluatedAtHostNs},
            {"acceptedPacketId", row.input.acceptedPacketId}, {"backendRenderSerial", row.backendSerial},
            {"backendSerialAvailable", row.backendAvailable}, {"backendSerialConflict", row.backendConflict},
            {"mainFrameStartNs", row.frameStartNs}, {"mainFrameEndNs", row.frameEndNs},
            {"submittedPoseMatched", row.input.poseMatched}, {"mainFrameEndSeconds", sample.observedSeconds},
            {"mainWorkUs", sample.cpuUs}, {"gpuRecordedScopeEnvelopeUs", sample.gpuUs},
            {"presentQueuedNs", sample.presentQueuedNs}, {"presentCount", sample.presentCount},
            {"gpuTimelineComparable", sample.gpuTimelineComparable}};
    };
    const auto adjacentValid = [&](size_t previous, size_t next)
    {
        if (next >= m_Samples.size() || previous + 1 != next || next >= m_InputRows.size()) return false;
        const auto& a = m_Samples[previous]; const auto& b = m_Samples[next];
        const auto& x = m_InputRows[previous]; const auto& y = m_InputRows[next];
        return x.valid && y.valid && x.input.phase == VansProfileInputPhase::Measuring &&
            y.input.phase == VansProfileInputPhase::Measuring && x.input.epoch == y.input.epoch &&
            x.input.sourceFingerprint == y.input.sourceFingerprint && x.input.captureId == y.input.captureId &&
            a.frameIndex != UINT64_MAX && b.frameIndex == a.frameIndex + 1 &&
            a.presentCount == 1 && b.presentCount == 1 && a.presentQueuedNs > 0 && b.presentQueuedNs > a.presentQueuedNs &&
            y.input.acceptedPacketId > x.input.acceptedPacketId && y.backendSerial > x.backendSerial &&
            y.input.rawSeconds > x.input.rawSeconds;
    };
    json rows = json::array(), pairs = json::array(), representatives = json::array();
    json before = nullptr, after = nullptr;
    if (aligned && !selected.empty())
    {
        const size_t first = selected.front(), last = selected.back();
        if (first && m_InputRows[first - 1].available &&
            m_InputRows[first - 1].input.rawSeconds < m_InputWindow.beginSeconds && adjacentValid(first - 1, first))
            before = rowJson(first - 1);
        else issue("missing or invalid immediate predecessor bracket");
        if (last + 1 < m_Samples.size() && m_InputRows[last + 1].available &&
            m_InputRows[last + 1].input.rawSeconds >= m_InputWindow.endSeconds && adjacentValid(last, last + 1))
            after = rowJson(last + 1);
        else issue("missing or invalid immediate successor bracket");
        for (size_t position = 0; position < selected.size(); ++position)
        {
            const size_t index = selected[position];
            if (index != first + position) issue("window selection contains an identity gap");
            if (!m_InputRows[index].valid) issue("window sample has invalid actual identity or Present count");
            rows.push_back(rowJson(index));
            const bool valid = index > 0 && adjacentValid(index - 1, index);
            json pair{{"sampleIndex", index}, {"valid", valid}};
            if (index)
            {
                pair["previousSampleIndex"] = index - 1;
                pair["previousProfilerFrameIndex"] = m_Samples[index - 1].frameIndex;
                pair["presentIntervalNs"] = valid ? json(m_Samples[index].presentQueuedNs - m_Samples[index - 1].presentQueuedNs) : json(nullptr);
            }
            if (!valid) issue("window Present pair is not an adjacent original valid sample pair");
            pairs.push_back(std::move(pair));
        }
    }
    json gpu = json::object(), cpu = json::array();
    if (vectorsAligned)
    {
        for (const auto& entry : m_GpuScopes)
        {
            auto values = json::array(); for (size_t index : selected) values.push_back(entry.second[index]);
            gpu[entry.first] = std::move(values);
        }
        for (const auto* entry : GetSortedCpuScopes())
        {
            const auto& key = entry->first;
            const auto& scope = entry->second;
            json inclusive = json::array(), self = json::array(), calls = json::array();
            for (size_t index : selected)
            { inclusive.push_back(scope.inclusive[index]); self.push_back(scope.exclusive[index]); calls.push_back(scope.calls[index]); }
            cpu.push_back({{"trackId", key.trackId}, {"track", scope.trackName},
                {"name", key.name.data()}, {"category", ProfileCategoryName(key.category)},
                {"waitScopeAnyRecorded", scope.wait}, {"inclusiveUs", std::move(inclusive)},
                {"selfUs", std::move(self)}, {"calls", std::move(calls)}});
        }
    }
    try
    {
        for (size_t index = 0; index < m_InputFrames.size(); ++index)
        {
            if (!m_InputFrames[index]) { issue("representative completed frame missing"); continue; }
            const auto& frame = *m_InputFrames[index]; const size_t sampleIndex = m_InputFrameSamples[index];
            if (sampleIndex >= m_InputRows.size() || sampleIndex >= m_Samples.size() ||
                frame.frameIndex != m_Samples[sampleIndex].frameIndex ||
                frame.captureId != m_InputRows[sampleIndex].input.captureId)
            { issue("representative sample identity mismatch"); continue; }
            json frozen = FrameInfoJson(frame);
            frozen["sourceSample"] = rowJson(sampleIndex);
            frozen["cpuTimelineOrigin"] = "HostMonotonicAbsolute";
            frozen["timestampUnits"] = "absolute microseconds within clockDomain/clockId";
            frozen["gpuTimelineOrigin"] = frame.cpuGpuTimelineCorrelated ? "CalibratedHostMonotonicAbsolute" : "IndependentDeviceDomain";
            frozen["scope"] = "Exact owned Observe projection: CPU physical Main-window intersections and logical GPU frame; CPU open flags retained, not every CPU scope belongs to this accepted packet";
            frozen["tracks"] = json::array(); frozen["events"] = json::array();
            for (uint32_t n = 0; n < frame.trackCount; ++n) frozen["tracks"].push_back(TrackJson(frame.tracks[n]));
            for (uint32_t n = 0; n < frame.eventCount; ++n) frozen["events"].push_back(EventJson(frame.events[n]));
            const std::string name = "profile_window_frame_" + std::to_string(index) + ".json";
            if (!WriteArtifact(std::filesystem::path(outputDir) / name, frozen.dump(2)))
                issue("representative file write failed");
            representatives.push_back({{"file", name}, {"sampleIndex", sampleIndex}, {"profilerFrameIndex", frame.frameIndex}});
        }
        const json report{{"configured", true}, {"valid", issues.empty()}, {"issues", issues},
            {"requestedRawSeconds", {m_InputWindow.beginSeconds, m_InputWindow.endSeconds}},
            {"selection", "begin <= actual submitted raw route elapsed < end; before fmod"},
            {"clockSource", "raw double frozen beside Evaluate; evaluatedAtProfilerHostNs separately sampled by that producer, not converted from steady_clock epoch"},
            {"identityDomains", "sampleIndex, profilerFrameIndex, captureId, acceptedPacketId and backendRenderSerial are distinct; values are not interchangeable"},
            {"originalSampleCount", m_Samples.size()}, {"unjoinedOriginalSampleCount", missing},
            {"rowCount", rows.size()}, {"scopeVectorsAligned", vectorsAligned},
            {"routeEpoch", epoch}, {"routeSourceFnv1a64", fingerprint},
            {"beforeBracket", before}, {"afterBracket", after},
            {"bracketScope", "Adjacent observed submitted frames bracket requested raw endpoints; discrete observations do not prove continuous-time exact endpoint coverage"},
            {"samples", rows}, {"presentPairs", pairs}, {"gpuScopesUs", gpu}, {"cpuScopesUs", cpu},
            {"scopeAccounting", "Existing full-capture vectors indexed by original sampleIndex. CPU I/self/calls use physical Main intersections; wait is scope-wide OR annotation. GPU same track/name instances sum; zero means zero recorded contribution in a valid sample, not proof of no execution. Parents and concurrent tracks overlap."},
            {"representatives", representatives},
            {"acceptanceScope", "Optional diagnostic only; original whole-route summary and capture decisions unchanged. Not no-profiler60FPS, physical scanout or full image-quality acceptance."}};
        return WriteArtifact(std::filesystem::path(outputDir) / "profile_input_window.json", report.dump(2));
    }
    catch (const std::exception& error)
    { VANS_LOG_ERROR("[Profiler] Input-window diagnostic export failed: " << error.what()); return false; }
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
    const auto directory = outputDir ? std::filesystem::u8path(outputDir) : VansLog::Get().DiagnosticsDirectory();
    if (directory.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec) return;
    std::ostringstream filename;
    filename << "profiler_frame_" << std::setfill('0') << std::setw(6) << frame.frameIndex << ".json";
    std::ofstream output(directory / filename.str());
    if (output.is_open())
        output << jsonFrame.dump(2);
}

void Vans::VansProfiler::DumpTraceJson(const char* outputDir) const
{
    const auto destination = outputDir ? std::filesystem::u8path(outputDir) : VansLog::Get().DiagnosticsDirectory();
    if (destination.empty()) return;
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
bool Vans::VansProfileCapture::DumpJson(const char*, const nlohmann::json*) const { return false; }
void Vans::VansProfiler::PrintTimeline() const {}
void Vans::VansProfiler::DumpFrameJson(const char*, uint64_t) const {}
void Vans::VansProfiler::DumpTraceJson(const char*) const {}

#endif
