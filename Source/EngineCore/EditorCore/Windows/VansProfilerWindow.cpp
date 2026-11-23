#include "VansProfilerWindow.h"
#if VANS_PROFILER_ENABLED
#include "../VansEditorWidgets.h"
#include "../VansEditorTheme.h"
#include "../VansEditorWindow.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace
{
    uint32_t CategoryBit(Vans::ProfileCategory category) { return 1u << static_cast<uint32_t>(category); }
}

VansGraphics::VansProfilerWindow::VansProfilerWindow()
{
    m_Logical = std::make_unique<Vans::ProfileFrame>();
    m_Window = std::make_unique<Vans::ProfileFrame>();
    if (const char* directory = std::getenv("FORESTENGINE_PROFILER_VERIFY_DIR")) m_VerifyOutputDirectory = directory;
}

void VansGraphics::VansProfilerWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI&) { DrawProfilerContents(); }

void VansGraphics::VansProfilerWindow::DrawProfilerContents()
{
#if VANS_PROFILER_ENABLED
    if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::Profiler)) return;
    VANS_PROFILE_SCOPE("Editor::ProfilerWindow", Vans::ProfileCategory::Editor);
    VansEditorFontScope font(VansEditorFont::Monospace);
    const int64_t verifyStart = m_VerifyOutputDirectory.empty() ? 0 : Vans::VansCpuProfiler::NowNs();
    if (!m_VerifyOutputDirectory.empty() && m_VerifyStage == 0) ImGui::SetNextWindowFocus();
    const bool visible = ImGui::Begin("Profiler", VansEditorWindow::WindowOpenState(VansEditorWindowId::Profiler), ImGuiWindowFlags_NoScrollWithMouse);
    if (!visible) { ImGui::End(); return; }
    const auto& trace = Vans::VansProfiler::Get().GetTrace();
    if (trace.frames.empty()) { ImGui::TextUnformatted("Waiting for captured frames"); ImGui::End(); return; }
    if (!m_VerifyOutputDirectory.empty() && m_VerifyStage == 0 && trace.frames.size() >= 64 &&
        std::any_of(trace.frames.rbegin(), trace.frames.rend(), [](const auto& frame)
        { return frame.gpuStatus == Vans::VansProfileGpuStatus::Complete; }))
        m_VerifyStage = 1;
    if (m_FollowLatest || m_SelectedFrame == UINT64_MAX)
    {
        const auto latest = std::find_if(trace.frames.rbegin(), trace.frames.rend(),
            [](const auto& frame) { return frame.frameEndNs != 0; });
        if (latest != trace.frames.rend()) m_SelectedFrame = latest->frameIndex;
    }
    if (m_SelectedFrame < trace.frames.front().frameIndex)
    { m_SelectedFrame = trace.frames.front().frameIndex; m_ResetView = true; }
    if (m_LogicalRevision != trace.revision || m_Logical->frameIndex != m_SelectedFrame)
    {
        Vans::VansProfiler::Get().BuildFrameSnapshot(m_SelectedFrame, *m_Logical);
        m_LogicalRevision = trace.revision;
    }
    const float paneHeight = ImGui::GetContentRegionAvail().y / VansEditorTheme::ContentScale();
    const bool compact = paneHeight < 350.0f;
    const bool shortPane = paneHeight < 190.0f;
    DrawToolbar(compact, shortPane);
    DrawInspector(compact);
    int drawnView = -1;
    if (ImGui::BeginTabBar("ProfilerViews"))
    {
        if (ImGui::BeginTabItem("Timeline", nullptr, (m_VerifyStage == 1 || m_VerifyStage == 4) ? ImGuiTabItemFlags_SetSelected : 0))
        {
            drawnView = 0;
            DrawTimelineView(shortPane);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Call Tree / Interval", nullptr, m_VerifyStage == 2 ? ImGuiTabItemFlags_SetSelected : 0))
        {
            drawnView = 1;
            DrawFrameHistory(shortPane);
            PrepareWindow();
            DrawHierarchy();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Events", nullptr, m_VerifyStage == 3 ? ImGuiTabItemFlags_SetSelected : 0))
        {
            drawnView = 2;
            DrawFrameHistory(shortPane);
            PrepareWindow();
            DrawRawEvents();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    if (verifyStart && m_VerifyStage >= 1 && m_VerifyStage <= 3 && drawnView == m_VerifyStage - 1)
    {
        const unsigned index = m_VerifyStage - 1;
        const double elapsed = (Vans::VansCpuProfiler::NowNs() - verifyStart) / 1000.0;
        m_VerifyDrawUs[index] += elapsed; ++m_VerifySamples[index];
        m_VerifyMaximumUs[index] = std::max(m_VerifyMaximumUs[index], elapsed);
    }
    AdvanceVerification();
    ImGui::End();
#endif
}

void VansGraphics::VansProfilerWindow::AdvanceVerification()
{
    if (m_VerifyOutputDirectory.empty() || m_VerifyStage <= 0 || m_VerifyStage > 6) return;
    auto& profiler = Vans::VansProfiler::Get();
    if (m_VerifyStage <= 3)
    {
        if (++m_VerifyStageFrames < 30) return;
        ++m_VerifyStage; m_VerifyStageFrames = 0;
        if (m_VerifyStage == 4)
        {
            const auto& frames = profiler.GetTrace().frames;
            m_SelectedFrame = frames[frames.size() - 4].frameIndex;
            m_FollowLatest = false; m_ResetView = true;
        }
        return;
    }
    if (m_VerifyStage == 4)
    {
        if (++m_VerifyStageFrames < 4) return;
        m_ViewStartUs += (m_ViewEndUs - m_ViewStartUs) * .2;
        m_ViewEndUs -= (m_ViewEndUs - m_ViewStartUs) * .2;
        if (m_Window->eventCount) m_SelectedEventId = m_Window->events[0].eventId;
        profiler.SetPaused(true); m_VerifyStage = 5; m_VerifyStageFrames = 0; return;
    }
    if (m_VerifyStage == 5)
    {
        if (++m_VerifyStageFrames < 4) return;
        profiler.SetPaused(false); m_VerifyStage = 6; m_VerifyStageFrames = 0; return;
    }
    if (++m_VerifyStageFrames < 8) return;
    m_VerifyStage = 7;
    const auto& trace = profiler.GetTrace();
    uint32_t windowGpuEvents = 0;
    for (uint32_t index = 0; index < m_Window->eventCount; ++index)
        if (m_Window->events[index].flags & Vans::ProfileEventFlagGpu) ++windowGpuEvents;
    nlohmann::json report{{"normalEditor", true}, {"sessionId", trace.sessionId},
        {"frames", trace.frames.size()}, {"events", trace.events.size()}, {"storageBytes", trace.GetStorageBytes()},
        {"selectedFrame", m_SelectedFrame}, {"selectedEvent", m_SelectedEventId},
        {"windowEvents", m_Window->eventCount}, {"windowTracks", m_Window->trackCount},
        {"windowHostMappedGpuEvents", windowGpuEvents},
        {"selectedGpuStatus", Vans::GetProfileGpuStatusName(m_Logical->gpuStatus)},
        {"windowTruncated", m_Window->overflow}, {"historySelection", !m_FollowLatest},
        {"pauseResume", !profiler.IsPaused()}, {"viewBeginUs", m_ViewStartUs}, {"viewEndUs", m_ViewEndUs},
        {"drawVertices", ImGui::GetWindowDrawList()->VtxBuffer.Size},
        {"drawIndices", ImGui::GetWindowDrawList()->IdxBuffer.Size}, {"callTreeExpansion", "first three levels during verification"},
        {"scope", "Native ImGui drawing/data-path verification; pixel appearance and manual interaction are not inferred."}};
    const auto& io = ImGui::GetIO();
    const auto& atlas = *io.Fonts;
    const auto atlasPixels = static_cast<uint64_t>(std::max(0, atlas.TexWidth)) * std::max(0, atlas.TexHeight);
    uint64_t glyphs = 0;
    for (const auto* font : atlas.Fonts) glyphs += font->Glyphs.Size;
    // 纹素载荷与驱动实际分配不同；帧几何取上一已完成的 ImGui::Render，不伪装当前未完成帧。
    report["fontAtlas"] = {{"fontRoles", atlas.Fonts.Size}, {"glyphs", glyphs},
        {"width", atlas.TexWidth}, {"height", atlas.TexHeight}, {"gpuFormat", "RGBA8"},
        {"gpuTexelPayloadBytes", atlasPixels * 4},
        {"cpuTexelPayloadBytes", atlasPixels * ((atlas.TexPixelsAlpha8 ? 1 : 0) + (atlas.TexPixelsRGBA32 ? 4 : 0))},
        {"scope", "Pixel payload only; excludes font glyph/index structures, staging and Vulkan allocator overhead"}};
    report["previousCompletedFrameGeometry"] = {{"vertices", io.MetricsRenderVertices},
        {"indices", io.MetricsRenderIndices}, {"renderWindows", io.MetricsRenderWindows},
        {"activeWindows", io.MetricsActiveWindows}};
    const char* views[] = {"timeline", "callTree", "events"};
    for (unsigned index = 0; index < 3; ++index)
        report["drawCpuUs"][views[index]] = {{"samples", m_VerifySamples[index]},
            {"mean", m_VerifySamples[index] ? m_VerifyDrawUs[index] / m_VerifySamples[index] : 0},
            {"maximum", m_VerifyMaximumUs[index]}};
    try
    {
        std::filesystem::create_directories(std::filesystem::u8path(m_VerifyOutputDirectory));
        std::ofstream output(std::filesystem::u8path(m_VerifyOutputDirectory) / "ui_verification.json"); output << report.dump(2);
        profiler.DumpTraceJson(m_VerifyOutputDirectory.c_str());
    }
    catch (const std::exception&) { /* 验证产物不可写时不得改变正常 Editor 行为。 */ }
}

void VansGraphics::VansProfilerWindow::DrawToolbar(bool compact, bool shortPane)
{
    auto& profiler = Vans::VansProfiler::Get();
    const auto& frame = *m_Logical;
    const auto& style = ImGui::GetStyle();
    const float scale = VansEditorTheme::ContentScale();
    const auto placeCheckbox = [&](const char* label, bool& value) {
        VansEditorWidgets::SameLineIfFits(ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize(label).x);
        return ImGui::Checkbox(label, &value);
    };
    const auto placeButton = [&](const char* label) {
        VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(label).x + 2.0f * style.FramePadding.x);
        return ImGui::Button(label);
    };
    bool paused = profiler.IsPaused();
    if (ImGui::Checkbox("Pause capture", &paused)) profiler.SetPaused(paused);
    if (placeCheckbox("Live", m_FollowLatest)) m_ResetView = true;
    placeCheckbox("CPU", m_ShowCpu);
    placeCheckbox("GPU", m_ShowGpu);
    placeCheckbox("Task flows", m_ShowFlows);
    if (placeButton("Export trace")) profiler.DumpTraceJson();
    if (placeButton("Fit")) m_ResetView = true;

    const auto drawFilters = [&](bool inlineFields) {
        const float fullWidth = ImGui::GetContentRegionAvail().x;
        const auto placeField = [&](const char* label, float desiredWidth, bool first = false) {
            const float labelWidth = ImGui::CalcTextSize(label).x + style.ItemInnerSpacing.x;
            const float width = std::clamp(fullWidth - labelWidth, 1.0f, desiredWidth * scale);
            if (inlineFields && !first)
                VansEditorWidgets::SameLineIfFits(width + labelWidth);
            ImGui::SetNextItemWidth(width);
        };
        placeField("Context frames", 66.0f, true);
        if (ImGui::SliderInt("Context frames", &m_ContextFrames, 1, 8)) m_ResetView = true;
        placeField("Search", 126.0f);
        ImGui::InputText("Search", m_SearchText, sizeof(m_SearchText));
        placeField("Thread / queue", 106.0f);
        const auto* selectedTrack = Vans::FindProfileTrack(*m_Window, m_SelectedTrack);
        if (ImGui::BeginCombo("Thread / queue", selectedTrack ? selectedTrack->name : "All tracks"))
        {
            if (ImGui::Selectable("All tracks", m_SelectedTrack == 0)) m_SelectedTrack = 0;
            for (const auto& track : profiler.GetTrace().tracks)
            {
                ImGui::PushID(static_cast<int>(track.trackId));
                char label[144]; std::snprintf(label, sizeof(label), "%s [%llu / %u]", track.name, track.threadId, track.trackId);
                if (ImGui::Selectable(label, m_SelectedTrack == track.trackId)) m_SelectedTrack = track.trackId;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    };
    if (shortPane)
    {
        if (placeButton("Filters"))
            ImGui::OpenPopup("ProfilerFilters");
        const float popupWidth = std::min(320.0f * scale, ImGui::GetWindowViewport()->WorkSize.x * .8f);
        ImGui::SetNextWindowSizeConstraints(ImVec2(popupWidth, 0), ImVec2(popupWidth, FLT_MAX));
        ImGui::SetNextWindowViewport(ImGui::GetWindowViewport()->ID);
        if (ImGui::BeginPopup("ProfilerFilters"))
        {
            drawFilters(false);
            ImGui::Separator();
            DrawTimeRangeControls();
            ImGui::EndPopup();
        }
    }
    else
    {
        drawFilters(true);
    }
    char mainText[40] = "unavailable", renderText[40] = "unavailable", latencyText[40] = "unavailable";
    if (frame.frameStartNs && frame.frameEndNs >= frame.frameStartNs) std::snprintf(mainText, sizeof(mainText), "%.3f ms", frame.mainWorkUs * .001);
    if (frame.renderStartNs && frame.renderEndNs >= frame.renderStartNs) std::snprintf(renderText, sizeof(renderText), "%.3f ms", (frame.renderEndNs - frame.renderStartNs) / 1e6);
    if (frame.frameStartNs && frame.renderEndNs) std::snprintf(latencyText, sizeof(latencyText), "%.3f ms", (frame.renderEndNs - frame.frameStartNs) / 1e6);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::Text("Logical #%llu | Main work %s | Render %s | submit latency %s", frame.frameIndex, mainText, renderText, latencyText);
    if (shortPane)
        VansEditorWidgets::SameLineIfFits(ImGui::GetTreeNodeToLabelSpacing() + ImGui::CalcTextSize("Frame details").x);
    const bool showDetails = ImGui::TreeNodeEx("Frame details", compact ? ImGuiTreeNodeFlags_None : ImGuiTreeNodeFlags_DefaultOpen);
    if (!showDetails)
    {
        ImGui::PopTextWrapPos();
        return;
    }
    if (frame.mainIntervalUs > 0) ImGui::Text("Previous Main Begin interval %.3f ms", frame.mainIntervalUs * .001);
    else ImGui::TextDisabled("Previous Main Begin interval unavailable");
    if (frame.presentIntervalUs > 0) ImGui::Text("Present enqueue interval %.3f ms (%.1f /s)", frame.presentIntervalUs * .001, 1e6 / frame.presentIntervalUs);
    else ImGui::TextDisabled("Present enqueue cadence unavailable");
    if (frame.gpuStatus == Vans::VansProfileGpuStatus::Complete)
        ImGui::Text("| GPU recorded %s %.3f ms", frame.gpuTimelineComparable ? "envelope" : "max queue span", frame.gpuDurationUs * .001);
    else if (frame.gpuDurationUs > 0)
        ImGui::Text("| GPU %s: partial recorded span %.3f ms", Vans::GetProfileGpuStatusName(frame.gpuStatus), frame.gpuDurationUs * .001);
    else ImGui::Text("| GPU %s", Vans::GetProfileGpuStatusName(frame.gpuStatus));
    if (frame.cpuGpuTimelineCorrelated && frame.frameStartNs && frame.gpuStatus == Vans::VansProfileGpuStatus::Complete)
        ImGui::TextDisabled("Logical Main Begin -> recorded GPU end estimate %.3f ms", (frame.gpuTimelineOriginUs + frame.gpuDurationUs - frame.frameStartNs / 1000.0) * .001);
    ImGui::TextDisabled("Elapsed wall time includes preemption. Wait = annotated wait/sleep. Gaps imply no OS state. GPU scope envelope includes pipeline waits; no SM busy claim.");
    if (frame.cpuGpuTimelineCorrelated)
        ImGui::TextDisabled("DEVICE -> QPC aligned | max deviation %.3f us | calibration age %.1f ms",
            frame.gpuCalibrationMaxDeviationNs / 1000.0, frame.gpuCalibrationAgeNs / 1e6);
    else ImGui::TextDisabled("GPU has no valid Host mapping: independent device panels below. Cross-domain overlap is unavailable.");
    const auto& trace = profiler.GetTrace();
    ImGui::Text("History %zu frames / %zu events / %.2f accounted MiB | evicted %llu | loss/stop ranges %zu%s",
        trace.frames.size(), trace.events.size(), trace.GetStorageBytes() / 1048576.0, trace.evictedEvents,
        trace.gaps.size(), m_Window->overflow ? " | WINDOW TRUNCATED" : "");
    if (frame.cpuGpuTimelineCorrelated) ImGui::TextDisabled("GPU alignment has uncertainty; overlaps smaller than the calibration bound are unresolved.");
    ImGui::Text("Dropped CPU %u / GPU %u%s | loss metadata evicted %llu", frame.droppedCpuEvents,
        frame.droppedGpuEvents, frame.overflow ? " | PARTIAL LOGICAL SNAPSHOT" : "", trace.evictedGapRanges);
    if (ImGui::TreeNode("Loss / retention ranges"))
    {
        for (const auto& gap : trace.gaps)
            ImGui::Text("%s | #%llu..%llu | Host %.3f..%.3f ms | count %llu", Vans::GetProfileGapReasonName(gap.reason),
                gap.firstFrame, gap.lastFrame, (gap.startNs / 1000.0 - m_OriginUs) * .001,
                (gap.endNs / 1000.0 - m_OriginUs) * .001, gap.count);
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Categories"))
    {
        for (unsigned category = 0; category <= static_cast<unsigned>(Vans::ProfileCategory::Other); ++category)
        {
            const auto value = static_cast<Vans::ProfileCategory>(category);
            bool enabled = IsCategoryVisible(value);
            const char* label = Vans::ProfileCategoryName(value);
            const bool changed = category == 0 ? ImGui::Checkbox(label, &enabled) : placeCheckbox(label, enabled);
            if (changed)
                m_FilterMask = enabled ? m_FilterMask | CategoryBit(value) : m_FilterMask & ~CategoryBit(value);
        }
        ImGui::TreePop();
    }
    ImGui::TreePop();
    ImGui::PopTextWrapPos();
}

void VansGraphics::VansProfilerWindow::DrawFrameHistory(bool shortPane)
{
    const auto& trace = Vans::VansProfiler::Get().GetTrace();
    const auto& frames = trace.frames;
    const auto retentionCutoff = std::max(trace.retainedStartNs, trace.lossMetadataBeforeNs);
    double maximum = 16667;
    for (const auto& frame : frames)
        maximum = std::max(maximum, frame.mainWorkUs);
    if (!shortPane)
        ImGui::TextDisabled("Main work (ms)  |  0–%.1f", maximum * .001);
    const auto origin = ImGui::GetCursorScreenPos();
    const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    const float height = (shortPane ? 18.0f : 42.0f) * VansEditorTheme::ContentScale();
    ImGui::InvisibleButton("Frame history - Main work (click to inspect)", ImVec2(width, height));
    auto* draw = ImGui::GetWindowDrawList();
    const auto border = VansEditorTheme::ColorU32(VansEditorColor::Line);
    const auto line = VansEditorTheme::ColorU32(VansEditorColor::Success);
    const auto incomplete = VansEditorTheme::ColorU32(VansEditorColor::Muted);
    draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), VansEditorTheme::ColorU32(VansEditorColor::Surface1));
    draw->AddLine(ImVec2(origin.x, origin.y + height * .5f), ImVec2(origin.x + width, origin.y + height * .5f), border);
    const double dx = width / frames.size();
    ImVec2 previous{};
    for (size_t index = 0; index < frames.size(); ++index)
    {
        const auto& frame = frames[index];
        const auto sampleColor = frame.frameStartNs < retentionCutoff ? incomplete : line;
        const float x = origin.x + static_cast<float>((index + .5) * dx);
        const ImVec2 point(x, origin.y + height * static_cast<float>(1 - std::clamp(frame.mainWorkUs / maximum, 0.0, 1.0)));
        if (index)
            draw->AddLine(previous, point, sampleColor);
        else if (frames.size() == 1)
            draw->AddCircleFilled(point, 1.5f, sampleColor);
        if (frame.frameIndex == m_SelectedFrame)
            draw->AddLine(ImVec2(x, origin.y), ImVec2(x, origin.y + height), VansEditorTheme::ColorU32(VansEditorColor::Warning));
        previous = point;
    }
    if (ImGui::IsItemHovered())
    {
        const auto index = std::min(frames.size() - 1, static_cast<size_t>(std::max(0.0, (ImGui::GetIO().MousePos.x - origin.x) / dx)));
        const auto& frame = frames[index];
        ImGui::SetTooltip("Logical #%llu | Main work %.3f ms | GPU %s\n%s", frame.frameIndex,
            frame.mainWorkUs * .001, Vans::GetProfileGpuStatusName(frame.gpuStatus),
            frame.frameStartNs < retentionCutoff ? "Some event detail is outside retained history" : "Click to inspect retained events");
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_SelectedFrame = frames[index].frameIndex; m_FollowLatest = false; m_ResetView = true;
            Vans::VansProfiler::Get().BuildFrameSnapshot(m_SelectedFrame, *m_Logical);
        }
    }
}

void VansGraphics::VansProfilerWindow::PrepareWindow()
{
    auto& profiler = Vans::VansProfiler::Get();
    m_OriginUs = m_Logical->frameStartNs / 1000.0;
    if (m_ResetView || m_FollowLatest)
    {
        const auto& frames = profiler.GetTrace().frames;
        const auto selected = std::find_if(frames.begin(), frames.end(), [&](const auto& frame) { return frame.frameIndex == m_SelectedFrame; });
        const size_t index = selected == frames.end() ? frames.size() - 1 : static_cast<size_t>(selected - frames.begin());
        const size_t first = index >= static_cast<size_t>(m_ContextFrames - 1) ? index - m_ContextFrames + 1 : 0;
        m_ViewStartUs = frames[first].frameStartNs / 1000.0 - m_OriginUs;
        m_ViewEndUs = std::max(m_Logical->frameEndNs, m_Logical->renderEndNs) / 1000.0 - m_OriginUs;
        m_ViewEndUs = std::max({m_ViewStartUs + 100, m_ViewEndUs, m_Logical->timelineDurationUs});
        m_ResetView = false;
    }
    RefreshWindowSnapshot();
}

void VansGraphics::VansProfilerWindow::RefreshWindowSnapshot()
{
    auto& profiler = Vans::VansProfiler::Get();
    const auto revision = profiler.GetTrace().revision;
    const double beginUs = m_OriginUs + m_ViewStartUs, endUs = m_OriginUs + m_ViewEndUs;
    if (m_WindowRevision == revision && m_WindowBeginUs == beginUs && m_WindowEndUs == endUs) return;
    profiler.BuildWindowSnapshot(beginUs, endUs, *m_Window);
    m_WindowRevision = revision;
    m_WindowBeginUs = beginUs;
    m_WindowEndUs = endUs;
}

void VansGraphics::VansProfilerWindow::DrawInspector(bool compact)
{
    if (!m_SelectedEventId) return;
    const auto& trace = Vans::VansProfiler::Get().GetTrace();
    const auto selected = std::find_if(trace.events.begin(), trace.events.end(), [&](const auto& event) { return event.eventId == m_SelectedEventId; });
    if (selected == trace.events.end()) { ImGui::TextDisabled("Selected event was evicted from bounded history"); return; }
    const auto& event = *selected;
    if (ImGui::TreeNodeEx("Selected event", compact ? ImGuiTreeNodeFlags_None : ImGuiTreeNodeFlags_DefaultOpen))
    {
        char logicalFrame[40] = "unattributed";
        if (event.logicalFrameIndex != UINT64_MAX) std::snprintf(logicalFrame, sizeof(logicalFrame), "#%llu", event.logicalFrameIndex);
        ImGui::Text("%s | event %llu | parent %llu | logical %s | track %u | capture %llu | flow %llu",
            event.name, event.eventId, event.parentEventId, logicalFrame, event.trackId, event.captureId, event.flowId);
        if (event.groupFlowId) ImGui::Text("Dependency group %llu", event.groupFlowId);
        ImGui::Text("Category: %s", Vans::ProfileCategoryName(event.category));
        ImGui::Text("Clock %s / %llu | [%.3f, %.3f] us | elapsed %.3f us | depth %u | flags 0x%x",
            event.clockDomain == Vans::VansProfileClockDomain::Host ? "Host" : "GPU device", event.clockId,
            event.startUs, event.endUs, event.endUs - event.startUs, event.depth, event.flags);
        if (event.timingUncertaintyNs) ImGui::Text("Host mapping uncertainty +/- %.3f us | raw ticks %llu..%llu",
            event.timingUncertaintyNs / 1000.0, event.deviceStartTicks, event.deviceEndTicks);
        if (event.flags & Vans::ProfileEventFlagOpen) ImGui::TextDisabled("Open scope: interval currently ends at the last collection boundary.");
        if (event.flags & Vans::ProfileEventFlagTruncated) ImGui::TextDisabled("Truncated at capture stop / pause; full scope duration is unavailable.");
        if (event.flowId && ImGui::TreeNode("Related task/group events"))
        {
            unsigned shown = 0;
            for (const auto& related : trace.events)
            {
                if (related.flowId != event.flowId && (!event.groupFlowId || (related.groupFlowId != event.groupFlowId && related.flowId != event.groupFlowId))) continue;
                if (++shown > 128) { ImGui::TextDisabled("Additional related events omitted"); break; }
                ImGui::PushID(reinterpret_cast<const void*>(static_cast<uintptr_t>(related.eventId)));
                if (ImGui::Selectable(related.name, related.eventId == m_SelectedEventId)) m_SelectedEventId = related.eventId;
                ImGui::SameLine(); ImGui::TextDisabled("track %u | logical #%llu | %.3f us", related.trackId, related.logicalFrameIndex, related.endUs - related.startUs);
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        ImGui::TreePop();
    }
}

void VansGraphics::VansProfilerWindow::DrawTimelineView(bool shortPane)
{
    const auto available = ImGui::GetContentRegionAvail();
    const float scale = VansEditorTheme::ContentScale();
    const bool showCalls = available.x >= 800.0f * scale && available.y >= 100.0f * scale;
    if (!showCalls)
    {
        DrawFrameHistory(shortPane);
        PrepareWindow();
        DrawTimeline(shortPane);
        return;
    }

    const float height = available.y - 2.0f * ImGui::GetStyle().CellPadding.y;
    if (!ImGui::BeginTable("ProfilerTimelineLayout", 2, ImGuiTableFlags_BordersInnerV |
        ImGuiTableFlags_NoPadOuterX | ImGuiTableFlags_SizingStretchProp))
        return;
    ImGui::TableSetupColumn("Calls", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("History and tracks", ImGuiTableColumnFlags_WidthStretch, 2.0f);
    ImGui::TableNextRow();
    // Update the interval from timeline input before rendering its call statistics.
    ImGui::TableSetColumnIndex(1);
    if (ImGui::BeginChild("ProfilerTimelineChart", ImVec2(0, height), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
    {
        DrawFrameHistory(shortPane);
        PrepareWindow();
        DrawTimeline(shortPane);
    }
    ImGui::EndChild();
    ImGui::TableSetColumnIndex(0);
    if (ImGui::BeginChild("ProfilerTimelineCalls", ImVec2(0, height)))
        DrawHierarchy(true);
    ImGui::EndChild();
    ImGui::EndTable();
}

void VansGraphics::VansProfilerWindow::DrawTimeRangeControls()
{
    ImGui::TextUnformatted("Host time (ms)");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("Relative to selected Main Begin. Wheel zooms, middle drag pans. Statistics use the visible interval.");
    const float timeLabelWidth = ImGui::CalcTextSize("Begin us").x + ImGui::GetStyle().ItemInnerSpacing.x;
    const float timeWidth = std::clamp(ImGui::GetContentRegionAvail().x - timeLabelWidth,
        1.0f, 120.0f * VansEditorTheme::ContentScale());
    VansEditorWidgets::SameLineIfFits(timeWidth + timeLabelWidth);
    ImGui::SetNextItemWidth(timeWidth);
    if (ImGui::InputDouble("Begin us", &m_ViewStartUs, 0, 0, "%.3f us")) m_FollowLatest = false;
    VansEditorWidgets::SameLineIfFits(timeWidth + timeLabelWidth);
    ImGui::SetNextItemWidth(timeWidth);
    if (ImGui::InputDouble("End us", &m_ViewEndUs, 0, 0, "%.3f us")) m_FollowLatest = false;
    if (!std::isfinite(m_ViewStartUs) || !std::isfinite(m_ViewEndUs))
        m_ResetView = true;
    else
        m_ViewEndUs = std::max(m_ViewStartUs + .01, m_ViewEndUs);
}

void VansGraphics::VansProfilerWindow::DrawTimeline(bool shortPane)
{
    const double preparedBegin = m_ViewStartUs, preparedEnd = m_ViewEndUs;
    if (!shortPane)
        DrawTimeRangeControls();
    if (m_ResetView)
        PrepareWindow();
    m_ViewEndUs = std::max(m_ViewStartUs + .01, m_ViewEndUs);
    const auto origin = ImGui::GetCursorScreenPos();
    const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ScrollbarSize);
    auto* draw = ImGui::GetWindowDrawList();
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::GetIO().MousePos.y >= origin.y &&
        ImGui::GetIO().MousePos.x >= origin.x && ImGui::GetIO().MousePos.x < origin.x + width)
    {
        auto& io = ImGui::GetIO();
        const double span = m_ViewEndUs - m_ViewStartUs;
        if (io.MouseWheel != 0)
        {
            const double fraction = std::clamp((io.MousePos.x - origin.x) / width, 0.0f, 1.0f);
            const double duration = std::clamp(span * std::pow(.8, io.MouseWheel), .01, 1e8);
            const double anchor = m_ViewStartUs + span * fraction;
            m_ViewStartUs = anchor - fraction * duration; m_ViewEndUs = m_ViewStartUs + duration; m_FollowLatest = false;
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
        { const double delta = io.MouseDelta.x * span / width; m_ViewStartUs -= delta; m_ViewEndUs -= delta; m_FollowLatest = false; }
    }
    if (preparedBegin != m_ViewStartUs || preparedEnd != m_ViewEndUs)
        RefreshWindowSnapshot();
    const double span = m_ViewEndUs - m_ViewStartUs;
    const float rulerHeight = ImGui::GetTextLineHeightWithSpacing();
    ImGui::InvisibleButton("Host time ruler", ImVec2(width, rulerHeight));
    if (std::isfinite(span) && span > 0.0)
    {
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        const float nominalLabelWidth = ImGui::CalcTextSize("-000.000").x + gap;
        const double interval = span / std::clamp(width / nominalLabelWidth, 1.0f, 12.0f);
        const double decade = std::pow(10.0, std::floor(std::log10(interval)));
        const double unit = interval / decade;
        const double step = decade * (unit <= 1.0 ? 1.0 : unit <= 2.0 ? 2.0 : unit <= 5.0 ? 5.0 : 10.0);
        const int digits = static_cast<int>(std::clamp(-std::floor(std::log10(step * .001)), 0.0, 6.0));
        const double firstTick = std::ceil(m_ViewStartUs / step) * step;
        float nextLabelX = origin.x;
        for (int tick = 0; tick <= 12; ++tick)
        {
            const double value = firstTick + tick * step;
            if (!(value <= m_ViewEndUs))
                break;
            const float x = origin.x + static_cast<float>((value - m_ViewStartUs) / span * width);
            char label[48];
            std::snprintf(label, sizeof(label), "%.*f", digits, value * .001);
            const float labelEnd = x + ImGui::CalcTextSize(label).x;
            if (x < nextLabelX || labelEnd > origin.x + width)
                continue;
            draw->AddText(ImVec2(x, origin.y), ImGui::GetColorU32(ImGuiCol_TextDisabled), label);
            nextLabelX = labelEnd + gap;
        }
    }
    ImGui::BeginChild("ProfilerTracks", ImVec2(0, 0), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_AlwaysVerticalScrollbar);
    if (!m_Window->eventCount)
        ImGui::TextDisabled("No retained host events in this interval");
    const auto child = ImGui::GetCursorScreenPos();
    m_FlowSources.clear(); m_FlowTargets.clear();
    float cursorY = child.y;
    for (const auto& track : Vans::VansProfiler::Get().GetTrace().tracks)
    {
        const auto* windowTrack = Vans::FindProfileTrack(*m_Window, track.trackId);
        if (windowTrack && windowTrack->eventCount) DrawTrackLane(*m_Window, *windowTrack,
            m_OriginUs + m_ViewStartUs, m_OriginUs + m_ViewEndUs, ImVec2(child.x, cursorY), width, cursorY);
    }
    const float hostBottom = cursorY;
    draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(child, ImVec2(child.x + width, hostBottom), true);
    for (const auto& frame : Vans::VansProfiler::Get().GetTrace().frames)
    {
        if (!frame.frameStartNs) continue;
        const double position = frame.frameStartNs / 1000.0 - m_OriginUs;
        if (position < m_ViewStartUs || position > m_ViewEndUs) continue;
        const float x = child.x + static_cast<float>((position - m_ViewStartUs) / span * width);
        draw->AddLine(ImVec2(x, child.y), ImVec2(x, hostBottom), IM_COL32(230, 200, 100, 100));
    }
    for (const auto& gap : Vans::VansProfiler::Get().GetTrace().gaps)
    {
        const auto projection = Vans::ProjectProfileEvent(gap.startNs / 1000.0, gap.endNs / 1000.0,
            m_OriginUs + m_ViewStartUs, m_OriginUs + m_ViewEndUs, width);
        if (projection.visible) draw->AddRectFilled(ImVec2(child.x + static_cast<float>(projection.begin), child.y),
            ImVec2(child.x + static_cast<float>(projection.end), hostBottom), IM_COL32(230, 70, 60, 35));
    }
    if (m_ShowFlows)
    {
        std::sort(m_FlowSources.begin(), m_FlowSources.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& target : m_FlowTargets)
        {
            const auto source = std::lower_bound(m_FlowSources.begin(), m_FlowSources.end(), target.first,
                [](const auto& item, uint64_t id) { return item.first < id; });
            for (auto match = source; match != m_FlowSources.end() && match->first == target.first; ++match)
                draw->AddLine(match->second, target.second, IM_COL32(235, 190, 80, 110));
        }
    }
    draw->PopClipRect();
    // 无校准的 GPU 明确另起时钟域，绝不复用 Host ruler。
    if (m_ShowGpu)
        for (uint32_t index = 0; index < m_Logical->trackCount; ++index)
        {
            const auto& track = m_Logical->tracks[index];
            if (track.type != Vans::ProfileTrackType::GpuQueue || !track.eventCount) continue;
            const auto& first = m_Logical->events[track.firstEventIndex];
            if (first.clockDomain == Vans::VansProfileClockDomain::Host) continue;
            ImGui::SetCursorScreenPos(ImVec2(child.x, cursorY));
            ImGui::Text("Independent GPU clock %llu | logical #%llu | local microseconds | no Host overlap claim", first.clockId, m_SelectedFrame);
            cursorY = ImGui::GetCursorScreenPos().y;
            DrawTrackLane(*m_Logical, track, 0, std::max(1.0, m_Logical->gpuDurationUs), ImVec2(child.x, cursorY), width, cursorY);
        }
    ImGui::EndChild();
}

void VansGraphics::VansProfilerWindow::DrawTrackLane(const Vans::ProfileFrame& frame, const Vans::ProfileTrack& track,
    double beginUs, double endUs, const ImVec2& origin, float width, float& cursorY)
{
    if ((!m_ShowCpu && track.type == Vans::ProfileTrackType::CpuThread) || (!m_ShowGpu && track.type == Vans::ProfileTrackType::GpuQueue)
        || (m_SelectedTrack && m_SelectedTrack != track.trackId)) return;
    uint16_t depth = 0;
    for (uint32_t index = track.firstEventIndex; index < track.firstEventIndex + track.eventCount; ++index)
        if (IsVisible(frame.events[index])) depth = std::max(depth, frame.events[index].depth);
    const float header = 21, bar = 18, height = header + (depth + 1) * bar + 4;
    auto* draw = ImGui::GetWindowDrawList();
    const auto mouse = ImGui::GetIO().MousePos;
    const bool hovered = ImGui::IsWindowHovered();
    char trackLabel[160];
    std::snprintf(trackLabel, sizeof(trackLabel), "%s  [track %u | %s %llu]", track.name, track.trackId,
        track.type == Vans::ProfileTrackType::CpuThread ? "TID" : "queue", track.threadId);
    draw->AddText(ImVec2(origin.x + 3, origin.y), IM_COL32(220, 225, 230, 255), trackLabel);
    for (uint32_t index = track.firstEventIndex; index < track.firstEventIndex + track.eventCount; ++index)
    {
        const auto& event = frame.events[index];
        if (!IsVisible(event)) continue;
        const auto projection = Vans::ProjectProfileEvent(event.startUs, event.endUs, beginUs, endUs, width);
        if (!projection.visible) continue;
        const float x0 = origin.x + static_cast<float>(projection.begin), x1 = origin.x + static_cast<float>(projection.end);
        const float y = origin.y + header + event.depth * bar;
        const ImVec2 top(x0, y), bottom(x1, y + bar - 2);
        const auto color = GetCategoryColor(event.category, event.flags);
        if (event.timingUncertaintyNs)
        {
            const float error = static_cast<float>(event.timingUncertaintyNs / 1000.0 / (endUs - beginUs) * width);
            draw->AddRectFilled(ImVec2(std::max(origin.x, x0 - error), y), ImVec2(std::min(origin.x + width, x1 + error), y + bar - 2), IM_COL32(100, 130, 255, 45));
        }
        if (x1 - x0 >= 1) draw->AddRectFilled(top, bottom, color);
        else draw->AddLine(top, ImVec2(x0, y + bar - 2), color); // 亚像素事件是点标记，不伪造持续时间。
        if (m_SelectedEventId == event.eventId) draw->AddRect(top, bottom, IM_COL32(255, 230, 130, 255));
        if (x1 - x0 > 36)
        {
            draw->PushClipRect(top, bottom, true);
            draw->AddText(ImVec2(x0 + 3, y), IM_COL32(255, 255, 255, 230), event.name);
            draw->PopClipRect();
        }
        // 精确区间命中；不可用 2px 最小宽度侵占相邻事件。短事件也可从 Events 表选择。
        if (hovered && mouse.x >= x0 && mouse.x < x1 && mouse.y >= y && mouse.y < y + bar - 2)
        {
            ImGui::SetTooltip("%s\nLogical #%llu | event %llu | %.3f us%s", event.name, event.logicalFrameIndex,
                event.eventId, event.endUs - event.startUs, (event.flags & Vans::ProfileEventFlagOpen) ? " (open)" : "");
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) m_SelectedEventId = event.eventId;
        }
        if (m_ShowFlows && event.flowId && (event.flags & Vans::ProfileEventFlagFlow))
        {
            const bool source = std::strstr(event.name, "Submit") || std::strstr(event.name, "GroupDone");
            auto& points = source ? m_FlowSources : m_FlowTargets;
            const float x = std::strstr(event.name, "GroupWait") || source ? x1 : x0;
            points.emplace_back(event.flowId, ImVec2(x, y + bar / 2));
        }
    }
    ImGui::SetCursorScreenPos(origin); ImGui::Dummy(ImVec2(width, height));
    cursorY = ImGui::GetCursorScreenPos().y;
}

void VansGraphics::VansProfilerWindow::DrawHierarchy(bool compact)
{
    if (!compact)
    {
        ImGui::Text("Host interval wall span %.3f ms. Per-track elapsed sums may exceed it. Calls = event instances intersecting interval.",
            (m_ViewEndUs - m_ViewStartUs) * .001);
        ImGui::TextDisabled("Self subtracts the union of direct child intersections on the same track/domain. Search/category filters do not change Self. Unmapped GPU uses Events / independent panels.");
    }
    const auto flags = ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;
    if (!ImGui::BeginTable("ProfilerCallTree", compact ? 3 : 8, flags))
        return;
    if (compact)
    {
        ImGui::TableSetupColumn("Call path", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Incl. ms", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Calls", ImGuiTableColumnFlags_WidthFixed);
    }
    else
    {
        for (const char* label : {"Call path", "Track", "Inclusive ms", "Self ms", "Calls", "Mean ms", "Max ms", "Category"})
            ImGui::TableSetupColumn(label);
    }
    ImGui::TableHeadersRow();
    const auto& frame = *m_Window;
    if (!frame.eventCount)
    {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextDisabled("No retained calls");
        ImGui::EndTable();
        return;
    }
    const auto statistics = Vans::ComputeProfileStatistics(frame.events.data(), frame.eventCount,
        m_OriginUs + m_ViewStartUs, m_OriginUs + m_ViewEndUs);
    m_HierarchyRows.clear();
    using Key = std::tuple<uint32_t, uint64_t, int, Vans::ProfileCategory, std::string_view>;
    std::map<Key, size_t> rows;
    std::unordered_map<uint64_t, size_t> eventRows;
    for (uint32_t index = 0; index < frame.eventCount; ++index)
    {
        const auto& event = frame.events[index];
        if (statistics[index].calls == 0) continue;
        const auto parent = eventRows.find(event.parentEventId);
        const int parentIndex = parent == eventRows.end() ? -1 : static_cast<int>(parent->second);
        const Key key{event.trackId, event.clockId, parentIndex, event.category, event.name};
        auto found = rows.find(key);
        if (found == rows.end())
        {
            const size_t rowIndex = m_HierarchyRows.size();
            HierarchyRow row; row.trackId = event.trackId; row.clockId = event.clockId;
            row.parent = parentIndex; row.depth = event.depth; row.category = event.category;
            std::snprintf(row.name, sizeof(row.name), "%s", event.name);
            m_HierarchyRows.push_back(std::move(row));
            if (parentIndex >= 0) m_HierarchyRows[parentIndex].children.push_back(rowIndex);
            found = rows.emplace(key, rowIndex).first;
        }
        auto& row = m_HierarchyRows[found->second];
        row.inclusiveUs += statistics[index].inclusiveUs; row.selfUs += statistics[index].selfUs;
        row.maxUs = std::max(row.maxUs, statistics[index].inclusiveUs); row.calls += statistics[index].calls;
        eventRows[event.eventId] = found->second;
    }
    const std::function<void(size_t)> drawRow = [&](size_t index)
    {
        const auto& row = m_HierarchyRows[index];
        const auto* rowTrack = Vans::FindProfileTrack(frame, row.trackId);
        const bool showType = rowTrack && (rowTrack->type == Vans::ProfileTrackType::GpuQueue ? m_ShowGpu : m_ShowCpu);
        const bool matches = showType && (!m_SelectedTrack || row.trackId == m_SelectedTrack) && IsCategoryVisible(row.category)
            && (m_SearchText[0] == 0 || std::strstr(row.name, m_SearchText));
        bool open = true;
        if (matches)
        {
            ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ImGui::PushID(static_cast<int>(row.trackId));
            ImGui::PushID(row.name); ImGui::PushID(static_cast<int>(row.category));
            const auto flags = ImGuiTreeNodeFlags_SpanAvailWidth | (row.children.empty() ? ImGuiTreeNodeFlags_Leaf : 0);
            if (!m_VerifyOutputDirectory.empty() && m_VerifyStage == 2 && row.depth < 3) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
            open = ImGui::TreeNodeEx("call", flags, "%s", row.name);
            if (compact)
            {
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                    ImGui::SetTooltip("%s\n%s | %s", row.name, rowTrack->name, Vans::ProfileCategoryName(row.category));
                ImGui::TableSetColumnIndex(1); ImGui::Text("%.4f", row.inclusiveUs * .001);
                ImGui::TableSetColumnIndex(2); ImGui::Text("%u", row.calls);
            }
            else
            {
                ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(rowTrack->name);
                ImGui::TableSetColumnIndex(2); ImGui::Text("%.4f", row.inclusiveUs * .001);
                ImGui::TableSetColumnIndex(3); ImGui::Text("%.4f", row.selfUs * .001);
                ImGui::TableSetColumnIndex(4); ImGui::Text("%u", row.calls);
                ImGui::TableSetColumnIndex(5); ImGui::Text("%.4f", row.inclusiveUs / row.calls * .001);
                ImGui::TableSetColumnIndex(6); ImGui::Text("%.4f", row.maxUs * .001);
                ImGui::TableSetColumnIndex(7); ImGui::TextUnformatted(Vans::ProfileCategoryName(row.category));
            }
        }
        if (open) for (const auto child : row.children) drawRow(child);
        if (matches && open) ImGui::TreePop();
        if (matches) { ImGui::PopID(); ImGui::PopID(); ImGui::PopID(); }
    };
    for (size_t index = 0; index < m_HierarchyRows.size(); ++index)
        if (m_HierarchyRows[index].parent < 0) drawRow(index);
    ImGui::EndTable();
}

void VansGraphics::VansProfilerWindow::DrawRawEvents()
{
    if (!ImGui::BeginTable("ProfilerEvents", 8, ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) return;
    for (const char* label : {"Name", "Track", "Logical frame", "Clock", "Start us", "Elapsed us", "Event ID", "Category"}) ImGui::TableSetupColumn(label);
    ImGui::TableHeadersRow();
    const auto drawEvents = [&](const Vans::ProfileFrame& frame, bool deviceOnly)
    {
        m_FilteredEventIndices.clear();
        for (uint32_t index = 0; index < frame.eventCount; ++index)
            if (IsVisible(frame.events[index]) && (!deviceOnly || frame.events[index].clockDomain == Vans::VansProfileClockDomain::GpuDevice))
                m_FilteredEventIndices.push_back(index);
        ImGuiListClipper clipper; clipper.Begin(static_cast<int>(m_FilteredEventIndices.size()));
        while (clipper.Step()) for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
        {
            const auto& event = frame.events[m_FilteredEventIndices[row]];
            const auto* track = Vans::FindProfileTrack(frame, event.trackId);
            ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ImGui::PushID(reinterpret_cast<const void*>(static_cast<uintptr_t>(event.eventId)));
            if (ImGui::Selectable(event.name, event.eventId == m_SelectedEventId)) m_SelectedEventId = event.eventId;
            ImGui::PopID();
            ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(track ? track->name : "?");
            ImGui::TableSetColumnIndex(2); if (event.logicalFrameIndex == UINT64_MAX) ImGui::TextDisabled("unattributed"); else ImGui::Text("%llu", event.logicalFrameIndex);
            ImGui::TableSetColumnIndex(3); ImGui::Text("%s/%llu", event.clockDomain == Vans::VansProfileClockDomain::Host ? "Host" : "Device", event.clockId);
            ImGui::TableSetColumnIndex(4); ImGui::Text("%.3f", event.startUs);
            ImGui::TableSetColumnIndex(5); ImGui::Text("%.3f", event.endUs - event.startUs);
            ImGui::TableSetColumnIndex(6); ImGui::Text("%llu", event.eventId);
            ImGui::TableSetColumnIndex(7); ImGui::TextUnformatted(Vans::ProfileCategoryName(event.category));
        }
    };
    drawEvents(*m_Window, false); drawEvents(*m_Logical, true);
    ImGui::EndTable();
}

bool VansGraphics::VansProfilerWindow::IsCategoryVisible(Vans::ProfileCategory category) const { return (m_FilterMask & CategoryBit(category)) != 0; }
bool VansGraphics::VansProfilerWindow::PassSearch(const Vans::ProfileEvent& event) const { return !m_SearchText[0] || std::strstr(event.name, m_SearchText); }
bool VansGraphics::VansProfilerWindow::IsVisible(const Vans::ProfileEvent& event) const
{
    return IsCategoryVisible(event.category) && PassSearch(event) && (!m_SelectedTrack || event.trackId == m_SelectedTrack)
        && ((event.flags & Vans::ProfileEventFlagGpu) ? m_ShowGpu : m_ShowCpu);
}

uint32_t VansGraphics::VansProfilerWindow::GetCategoryColor(Vans::ProfileCategory category, uint16_t flags) const
{
    if ((flags & Vans::ProfileEventFlagWait) != 0)
        return IM_COL32(220, 70, 70, 220);
    if ((flags & Vans::ProfileEventFlagGpu) != 0 || category == Vans::ProfileCategory::GPU)
        return IM_COL32(105, 125, 255, 230);

    switch (category)
    {
    case Vans::ProfileCategory::Frame:         return IM_COL32(180, 180, 180, 230);
    case Vans::ProfileCategory::Editor:        return IM_COL32(190, 120, 255, 230);
    case Vans::ProfileCategory::Script:        return IM_COL32(240, 190, 70, 230);
    case Vans::ProfileCategory::Physics:       return IM_COL32(90, 180, 255, 230);
    case Vans::ProfileCategory::Animation:     return IM_COL32(255, 150, 80, 230);
    case Vans::ProfileCategory::Particles:     return IM_COL32(255, 100, 170, 230);
    case Vans::ProfileCategory::Audio:         return IM_COL32(80, 210, 170, 230);
    case Vans::ProfileCategory::Video:         return IM_COL32(80, 180, 100, 230);
    case Vans::ProfileCategory::RuntimeUI:     return IM_COL32(130, 220, 240, 230);
    case Vans::ProfileCategory::RenderPrepare: return IM_COL32(100, 210, 120, 230);
    case Vans::ProfileCategory::CommandRecord: return IM_COL32(110, 170, 255, 230);
    case Vans::ProfileCategory::VulkanSubmit:  return IM_COL32(120, 130, 255, 230);
    case Vans::ProfileCategory::JobSystem:     return IM_COL32(170, 170, 90, 230);
    case Vans::ProfileCategory::IO:            return IM_COL32(150, 150, 220, 230);
    default:                                   return IM_COL32(120, 190, 120, 230);
    }
}


#else
VansGraphics::VansProfilerWindow::VansProfilerWindow() = default;
void VansGraphics::VansProfilerWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI&) {}
#endif
