#include "../EngineCore/RenderCore/BRDFData/VansTextureRadianceChange.h"
#include <chrono>
#include <cstdlib>
#include "../EngineCore/RenderCore/GICore/VansGIProbeWork.h"
#include "../EngineCore/RenderCore/GICore/VansGIProbeQueue.h"
#include "../EngineCore/RenderCore/GICore/VansGIFrameCost.h"
#include "../EngineCore/RenderCore/GICore/VansGIMemoryPublication.h"
#include "../EngineCore/RenderCore/GICore/VansGIFrameWorkPublication.h"
#include "../EngineCore/Util/VansProfiler.h"
#include <cstdio>
#include <cstring>
#include "../EngineCore/RenderCore/GICore/VansGILightingChangeTracker.h"
#include "../EngineCore/RenderCore/GICore/VansSSGIHistory.h"
#include "../EngineCore/RenderCore/GICore/VansGIReceiverVisibility.h"
#include "../EngineCore/RenderCore/GICore/VansGIScrollingGrid.h"
#include "../EngineCore/RenderCore/VansRenderSceneSnapshot.h"
#include "../EngineCore/RenderCore/VansScene.h"
#include "../EngineCore/EngineAPILayer/Private/EngineAPIImpl.h"
#include "../EngineCore/EditorCore/VansSceneEditService.h"
#include "../EngineCore/EditorCore/VansEditorAssetSaveService.h"
#include "../EngineCore/SceneCore/VansSceneDocumentLoader.h"
#include "../EngineCore/SceneCore/VansSceneRenderSettingsConfigReader.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include <chrono>
#include <fstream>
#include <nlohmann/json.hpp>
#include <iostream>
#include <map>
#include <limits>
#include <array>
#include <set>
#include <stdexcept>

namespace
{
    using namespace VansGraphics;
    void Check(bool passed, const char* message) { if (!passed) throw std::runtime_error(message); }

    void QueueEpochOwnership()
    {
        uint32_t serial=UINT32_MAX-1u;
        Check(AdvanceGIProbeQueueSerial(serial)&&serial==UINT32_MAX,"GI queue lost its last valid serial");
        GIProbeQueueFrame frame;frame.frame={serial,0,1,0};frame.regions[0].shape.x=1;
        frame.supportViewGuard=glm::vec4(.001f,.002f,0,0);
        frame.regions[0].work.w=100;frame.regions[0].spacing=glm::vec4(.5f);
        const std::vector<uint32_t> ids{0};
        std::vector<uint8_t> packet;std::string error;
        Check(PackGIProbeQueueFrame(frame,{ids},{},packet,error),"Last GI serial could not be packed");
        const auto retained=packet;
        const auto validGuard=frame.supportViewGuard;
        for(glm::vec4 invalidGuard:{glm::vec4(-.001f,0,0,0),glm::vec4(0,std::numeric_limits<float>::infinity(),0,0),
            glm::vec4(std::numeric_limits<float>::quiet_NaN(),0,0,0),glm::vec4(0,0,1,0)})
        {
            frame.supportViewGuard=invalidGuard;
            Check(!PackGIProbeQueueFrame(frame,{ids},{},packet,error) && packet==retained,
                "Invalid support guard replaced a valid queue packet");
        }
        frame.supportViewGuard=validGuard;
        Check(GIProbeQueueSerialExhausted(serial)&&!AdvanceGIProbeQueueSerial(serial)&&serial==UINT32_MAX,
            "Exhausted GI serial wrapped and aliased old request stamps");
        frame.frame.x=0;
        Check(!PackGIProbeQueueFrame(frame,{ids},{},packet,error)&&packet==retained,"Invalid zero serial replaced a valid packet");
        serial=0;Check(AdvanceGIProbeQueueSerial(serial)&&serial==1,"A new resource epoch did not start at serial one");
        frame.frame.x=serial;Check(PackGIProbeQueueFrame(frame,{ids},{},packet,error),"New GI epoch could not be packed");
        GIProbeQueueFrame decoded;std::memcpy(&decoded,packet.data(),sizeof(decoded));
        Check(decoded.frame.x==1&&!GIProbeQueueSerialExhausted(serial) && decoded.supportViewGuard==frame.supportViewGuard,
            "New epoch retained exhausted frame identity or lost its support view guard");
        std::cout<<"[GIQueueEpoch] PASS: last valid frame, no wrap, atomic rejection and new-epoch packing\n";
    }

    void MemoryPublicationOwnership()
    {
        VansGIMemoryPublication publication;
        Check(!publication.Read().Available(), "Empty GI memory publication became available");
        publication.PublishConsumer(&VansGIMemorySnapshot::receiver, {10, 16, 0});
        publication.PublishConsumer(&VansGIMemorySnapshot::ssgi, {20, 32, 64});
        publication.PublishConsumer(&VansGIMemorySnapshot::ambientSky, {4, 8, 16});
        Check(publication.Read().ActiveAllocationBytes() == 136, "Consumer memory did not sum actual allocations");
        VansGIProbeMemory probes;
        probes.available = true; probes.regionCount = 1;
        probes.regions[0].stableId = 7; probes.regions[0].storage = {30, 48, 64};
        probes.world = {8, 16, 0};
        publication.PublishProbes(probes, 0);
        auto memory = publication.Read();
        Check(memory.probes.regions[0].stableId == 7 && memory.ActiveAllocationBytes() == 264 &&
            memory.publishedRetainedPeakBytes == 264 && memory.ssgi.imageAllocationBytes == 64,
            "Probe publication replaced consumer data or omitted its peak");
        const auto retiredBytes = memory.probes.ActiveAllocationBytes();
        publication.PublishProbes({}, retiredBytes);
        memory = publication.Read();
        Check(memory.Available() && !memory.probes.available && memory.ActiveAllocationBytes() == 136 &&
            memory.retiredAllocationBytes == 128 && memory.publishedRetainedPeakBytes == 264,
            "Probe retirement counted or cleared independent consumer allocations");
        publication.PublishConsumer(&VansGIMemorySnapshot::ssgi, {20, 32, 128});
        Check(publication.Read().publishedRetainedPeakBytes == 328, "Consumer resize omitted simultaneous retired allocations");
        publication.Retire(128);
        publication.PublishConsumer(&VansGIMemorySnapshot::receiver, {});
        publication.PublishConsumer(&VansGIMemorySnapshot::ssgi, {});
        publication.PublishConsumer(&VansGIMemorySnapshot::ambientSky, {});
        memory = publication.Read();
        Check(!memory.Available() && memory.ActiveAllocationBytes() == 0 && memory.retiredAllocationBytes == 0 &&
            memory.publishedRetainedPeakBytes == 328, "GI cleanup lost peak or retained active storage");
    }
    void WorkPublicationOwnership()
    {
        VansGIFrameWorkPublication publication;
        Check(!publication.Read().probes.available && !publication.Read().consumers.available,
            "Empty work publication fabricated a completed frame");
        VansGIProbeFrameWork probes;
        probes.available = true; probes.renderFrameNumber = 40; probes.profilerFrameIndex = 400;
        probes.regionCount = 1; probes.regions[0].stableId = 7; probes.regions[0].primaryRays = 16;
        publication.PublishProbes(probes);
        VansGIConsumerFrameWork screen;
        screen.renderFrameNumber = 41; screen.profilerFrameIndex = 410;
        screen.receiver.visibilityWorldInvocations = 65536;
        screen.ssgi.cacheTexels = 35; screen.ambientSky.updatedCells = 22;
        publication.PublishConsumers(screen);
        Check(!publication.Read().consumers.available, "Uncompleted screen work became available");
        screen.available = true;
        publication.PublishConsumers(screen);
        auto result = publication.Read();
        Check(result.probes.renderFrameNumber == 40 && result.probes.profilerFrameIndex == 400 &&
            result.probes.regions[0].stableId == 7 && result.consumers.renderFrameNumber == 41 &&
            result.consumers.profilerFrameIndex == 410 && result.consumers.ssgi.cacheTexels == 35,
            "Independent probe/screen completion identity or work was lost");
        publication.PublishProbes({});
        Check(!publication.Read().probes.available && publication.Read().consumers.ambientSky.updatedCells == 22,
            "Probe resource replacement erased completed screen work");
        auto old = screen; old.renderFrameNumber = 39; old.ssgi.cacheTexels = 99;
        publication.PublishConsumers(old);
        Check(publication.Read().consumers.ssgi.cacheTexels == 35,
            "Out-of-order slot retirement replaced newer screen work");
        // 后续成功空帧必须清除上一帧工作量；不是把零工作误判为没有新完成帧。
        screen = {}; screen.available = true; screen.renderFrameNumber = 42;
        publication.PublishConsumers(screen);
        Check(publication.Read().consumers.renderFrameNumber == 42 &&
            publication.Read().consumers.receiver.visibilityWorldInvocations == 0 &&
            publication.Read().consumers.ssgi.cacheTexels == 0,
            "Completed zero-work frame retained prior work");
        std::cout << "[GIFrameWork] PASS: independent identities, uncompleted rejection, probe reset, slot order and completed zero work\n";
    }

    void FrameCostOwnership()
    {
        auto storage = std::make_unique<Vans::ProfileFrame>(); auto& frame = *storage;
        Check(!BuildGIFrameCostSnapshot(frame, false).hasFrame, "Empty profiler frame became a zero-cost GI sample");
        frame.frameIndex = 37; frame.gpuStatus = Vans::VansProfileGpuStatus::Complete;
        const auto noScopes = BuildGIFrameCostSnapshot(frame, true);
        Check(noScopes.hasFrame && !noScopes.cpuValid && !noScopes.gpuValid,
            "A completed frame without GI scopes became a measured zero cost");
        frame.trackCount = 3;
        for (uint32_t index = 0; index < frame.trackCount; ++index)
        {
            frame.tracks[index].trackId = index + 1;
            frame.tracks[index].type = index ? Vans::ProfileTrackType::GpuQueue : Vans::ProfileTrackType::CpuThread;
        }
        const auto add = [&](GICostStage stage, uint32_t track, double begin, double end) -> Vans::ProfileEvent& {
            auto& event = frame.events[frame.eventCount++];
            std::snprintf(event.name, sizeof(event.name), "%s", GIProfileScope(stage));
            event.trackId = track; event.startUs = begin; event.endUs = end;
            event.flags = GICostStages[size_t(stage)].gpu ? Vans::ProfileEventFlagGpu : Vans::ProfileEventFlagNone;
            return event;
        };
        add(GICostStage::ProbeUpdate, 2, 0, 1000);
        add(GICostStage::ProbeRadiance, 2, 0, 600);
        add(GICostStage::ProbeRadiance, 2, 400, 800); // 同阶段重叠也只统计一次。
        add(GICostStage::ProbeAtlas, 2, 800, 1000);
        add(GICostStage::AmbientSky, 3, 100, 600); // 跨队列不能当作关键路径并集。
        add(GICostStage::WorldUpload, 2, 1100, 1100); // 实测零与未采集不同。
        add(GICostStage::ProbePrepare, 1, 0, 200);
        add(GICostStage::WorldPublish, 1, 50, 100);
        // Detailed children cannot inflate the existing queue interval union.
        add(GICostStage::ReceiverPrepare, 2, 200, 500);
        add(GICostStage::ReceiverCandidates, 2, 250, 450);
        add(GICostStage::DemandCollect, 2, 100, 200);
        auto result = BuildGIFrameCostSnapshot(frame, true);
        const auto close = [](double a, double b) { return std::abs(a-b) < 1e-10; };
        Check(result.hasFrame && result.capturing && result.cpuValid && result.gpuValid && result.frameIndex == 37,
            "GI cost lost resolved frame identity or capture state");
        Check(close(result.gpuScopedMilliseconds, 1.5) && close(result.cpuScopedMilliseconds, .2),
            "GI cost double counted nested/overlapping scopes or collapsed distinct queues");
        Check(close(result.stages[size_t(GICostStage::ProbeRadiance)].milliseconds, .8) &&
            result.stages[size_t(GICostStage::ProbeRadiance)].samples == 2 &&
            result.stages[size_t(GICostStage::WorldUpload)].samples == 1 &&
            result.stages[size_t(GICostStage::ScreenTrace)].samples == 0, "GI stage union or absent sample semantics differ");
        Check(close(result.stages[size_t(GICostStage::ReceiverCandidates)].milliseconds, .2) &&
            result.stages[size_t(GICostStage::ReceiverCandidates)].samples == 1 &&
            close(result.stages[size_t(GICostStage::DemandCollect)].milliseconds, .1),
            "Detailed GI children were absent or double-counted");
        frame.gpuStatus = Vans::VansProfileGpuStatus::Pending; result = BuildGIFrameCostSnapshot(frame, true);
        Check(!result.gpuValid && result.cpuValid && result.gpuScopedMilliseconds == 0 &&
            result.stages[size_t(GICostStage::ProbeUpdate)].samples == 0, "Unretired GPU frame published cost");
        frame.gpuStatus = Vans::VansProfileGpuStatus::Complete; frame.droppedGpuEvents = 1;
        Check(!BuildGIFrameCostSnapshot(frame, true).gpuValid, "Dropped GPU samples published partial cost");
        frame.droppedGpuEvents = 0;
        frame.events[0].endUs = std::numeric_limits<double>::quiet_NaN();
        Check(!BuildGIFrameCostSnapshot(frame, true).gpuValid, "Nonfinite GPU cost accepted");
        frame.events[0].endUs = -1;
        Check(!BuildGIFrameCostSnapshot(frame, true).gpuValid, "Negative GPU duration accepted");
        frame.events[0].endUs = 1000; frame.events[0].trackId = 1;
        Check(!BuildGIFrameCostSnapshot(frame, true).gpuValid, "GPU scope on a CPU track accepted");
        frame.events[0].trackId = 2; frame.events[0].flags = 0;
        Check(!BuildGIFrameCostSnapshot(frame, true).gpuValid, "Missing GPU flag silently removed GI cost");
        frame.events[0].flags = Vans::ProfileEventFlagGpu; frame.overflow = true;
        result = BuildGIFrameCostSnapshot(frame, false);
        Check(!result.cpuValid && !result.gpuValid, "Overflow cost frame accepted");
        frame.overflow = false; result = BuildGIFrameCostSnapshot(frame, false);
        Check(!result.capturing && result.gpuValid && result.frameIndex == 37, "Paused capture disguised last sample as live data");
        // 经真实 profiler 的 CPU/GPU 组帧发布后由 API 读取，不能另建时间轴。
        auto& profiler = Vans::VansProfiler::Get();
        const bool captured = profiler.IsCaptureEnabled(), paused = profiler.IsPaused();
        struct RestoreCapture
        {
            Vans::VansProfiler& profiler; bool captured, paused;
            ~RestoreCapture() { profiler.EndFrame(); profiler.SetPaused(paused); profiler.SetCaptureEnabled(captured); }
        } restore{profiler, captured, paused};
        profiler.SetPaused(false); profiler.SetCaptureEnabled(true); profiler.BeginFrame();
        const auto publishedIndex = profiler.GetActiveFrameIndex();
        profiler.MarkCurrentFrameHasRender(); profiler.EndFrame();
        Vans::VansCpuProfiler::Get().BindCurrentThreadToFrame(publishedIndex);
        Vans::VansCpuProfiler::Get().EndRenderFrame(publishedIndex);
        Vans::VansGpuResolvedFrame resolved;
        resolved.frameIndex = publishedIndex; resolved.eventCount = 6;
        resolved.laneEventCount[0] = 5; resolved.laneEventCount[1] = 1;
        for (uint32_t index = 0; index < resolved.eventCount; ++index)
        {
            resolved.events[index] = frame.events[index];
            resolved.events[index].trackId -= 1;
            resolved.events[index].eventId = index + 1;
            resolved.events[index].category = Vans::ProfileCategory::GPU;
        }
        profiler.SubmitGpuFrame(resolved); profiler.BeginFrame();
        auto scene = std::make_unique<VansScene>();
        Vans::EditorAPI::EngineAPIImpl api(scene.get(), nullptr);
        const auto apiCost = api.GetGIFrameCost();
        Check(apiCost.hasFrame && apiCost.gpuValid && apiCost.frameIndex == publishedIndex &&
            close(apiCost.gpuScopedMilliseconds, 1.5), "GI API did not consume the actual resolved profiler frame");
        std::cout << "[GIFrameCost] PASS: resolved identity, nested/overlap unions, independent queues, absent/zero, incomplete/dropped/invalid rejection, paused capture and API ownership\n";
    }

    void ScreenLightingHistoryOwnership()
    {
        VansSSGIHistory history;
        const auto first=history.PrepareFrame(0,0,{.01f,-.02f});
        Check(first.frame.screenSize==glm::vec4(1) &&
            first.frame.frameParams==glm::vec4(0,.01f,-.02f,0) &&
            first.frame.lightingMaximum.w==4 && first.control==glm::uvec4(0),
            "Initial SSGI frame inputs are invalid");
        bool rejected=false;
        try { history.PrepareFrame(1,1,{}); } catch(const std::logic_error&) { rejected=true; }
        Check(rejected,"An unresolved SSGI frame was silently replaced");
        history.ResolveRecordedFrame(true);
        history.ResolveRecordedFrame(false);
        Check(history.HasHistory() && history.WriteIndex()==1,
            "Empty frame-start cancellation invalidated submitted history");

        VansGILightingChanges change;
        change.local=VansGILightingBounds{{-1,-2,-3},{1,2,3}};
        history.NotifyLighting(change,4);
        change.local=VansGILightingBounds{{20,30,40},{21,31,41}};
        history.NotifyLighting(change,0);
        history.SetProbeLightingInput(true);
        const auto local=history.PrepareFrame(17,13,{},2u);
        Check(local.frame.frameParams.w==2 && local.frame.lightingMinimum==glm::vec4(-5,-6,-7,1) &&
            local.frame.lightingMaximum==glm::vec4(21,31,41,5) &&
            local.control==glm::uvec4(1,1,2,0),
            "New local bounds, weight or accepted probe input identity were lost");
        history.ResolveRecordedFrame(false);
        const auto retry=history.PrepareFrame(17,13,{},2u);
        Check(history.WriteIndex()==1 && retry.frame.frameParams.x==0 &&
            retry.frame.lightingMinimum==local.frame.lightingMinimum &&
            retry.frame.lightingMaximum==local.frame.lightingMaximum && retry.control==local.control,
            "Rejected submission consumed input or advanced phase");
        history.ResolveRecordedFrame(true);
        history.SetProbeLightingInput(false);
        for(uint32_t accepted=0;accepted<2u*SSGI_CLIPMAP_SAMPLING_PERIOD;++accepted)
        {
            const float expected=float(4u+(2u+accepted)%SSGI_CLIPMAP_SAMPLING_PERIOD);
            history.Invalidate();
            const auto input=history.PrepareFrame(17,13,{},1u);
            Check(input.frame.frameParams==glm::vec4(0) && input.frame.lightingMaximum.w==expected &&
                input.control==glm::uvec4(0,1,1,0),
                "Camera invalidation lost lighting history, repeated an event or starved sampling");
            history.ResolveRecordedFrame(true);
        }
        const auto omitted=history.WriteIndex();
        history.ResolveRecordedFrame(true,true);
        Check(!history.HasHistory() && history.WriteIndex()==omitted,
            "An omitted SSGI pass advanced history");
        history.Reset();
        Check(history.WriteIndex()==0 && history.PrepareFrame(17,13,{}).control==glm::uvec4(0),
            "Scene reset retained SSGI history inputs");
        history.ResolveRecordedFrame(false);
    }

    void ReceiverGeometryOwnership()
    {
        VansGIReceiverVisibility receiver;
        receiver.frame = 100;
        VansGIWorldQueryPublication world{20, 0, {}};
        Check(receiver.PrepareGeometry(10, world, 0x800au).regions.x == ((1u << kGIMaximumRegionCount) - 1u), "first scene geometry affects every receiver region");
        receiver.ResolveRecordedFrame(true);
        Check(receiver.frame == 101, "geometry invalidation must preserve receiver rotation");
        world.generation = 21;
        Check(receiver.PrepareGeometry(11, world, 0x800au).regions.x == ((1u << kGIMaximumRegionCount) - 1u),
            "simultaneous geometry changes must not cancel through XOR (10^20 == 11^21)");
        receiver.ResolveRecordedFrame(true);
        world.sequence = 1;
        world.changes.geometry = GIWorldBounds{{-2,-3,-4},{5,6,7}};
        world.changes.residency = GIWorldBounds{{10,20,30},{40,50,60}};
        const auto change = receiver.PrepareGeometry(11, world, 0x800au);
        Check(change.regions.x == 0 && change.regions.y == 0x800au &&
            change.geometryMin == glm::vec4(-2,-3,-4,1) && change.geometryMax == glm::vec4(5,6,7,0) &&
            change.residencyMin == glm::vec4(10,20,30,1) && change.residencyMax == glm::vec4(40,50,60,0),
            "contiguous world publication must carry both bounds and preserve hardware-only regions");
        Check(receiver.frame == 102, "world publication must not restart receiver ages or fair rotation");
        receiver.ResolveRecordedFrame(false);
        Check(receiver.frame == 0 && receiver.PrepareGeometry(11, world, 0x800au).regions.y == 0x800au,
            "failed frame must discard history and retain unconsumed geometry invalidation");
        receiver.ResolveRecordedFrame(true);
        Check(!receiver.PrepareGeometry(11, world, 0x800au).Any(), "submitted geometry must not invalidate again");
        receiver.ResolveRecordedFrame(true);
        world.sequence = 3;
        Check(receiver.PrepareGeometry(11, world, 0x800au).regions.x == 0x800au,
            "skipped publication must invalidate all world queries instead of using incomplete bounds");
        receiver.ResolveRecordedFrame(true);
        world.generation = 22; world.sequence = 0;
        Check(receiver.PrepareGeometry(11, world, 0x800au).regions.x == 0x800au,
            "replaced world owner must invalidate every world query");
        receiver.ResolveRecordedFrame(true);
        ++world.sequence; world.changes = {};
        Check(!receiver.PrepareGeometry(11, world, 0x800au).Any(), "empty-world publication must retain visibility");
        receiver.ResolveRecordedFrame(true);
        ++world.sequence; world.changes.geometry = GIWorldBounds{{-1,-1,-1},{1,1,1}};
        Check(!receiver.PrepareGeometry(11, world, 0u).Any(), "unused world provider must not invalidate hardware-only regions");
    }

	class CapturingSceneAuthoringHost final : public Vans::IVansSceneAuthoringHost
	{
	public:
		Vans::VansSceneDocument* SceneDocument() const override { return document; }
		Vans::VansSceneAuthoringResult SetSceneValue(
			const Vans::DocumentPropertyPath& path,
			Vans::VansSerializedValue value) override
		{
			captured.push_back({ path.propertyPointer, value });
			if (!edits)
				return { true, {} };
			const Vans::SceneEditResult result = edits->Set(path, std::move(value));
			return { result.success, result.message };
		}
        Vans::VansSceneAuthoringResult CommitSceneValues(std::vector<Vans::VansSceneAuthoringValue> values,
            std::uint64_t expectedState,const Vans::VansSceneAuthoringCommit& commit) override
        {
            if(!edits) return {false,"Capture-only host cannot commit a Scene transaction"};
            const auto result=edits->CommitValues(std::move(values),expectedState,commit);
            return {result.success,result.message};
        }
		std::vector<Vans::EditorAPI::ScenePropertyEdit> Take()
		{
			auto result = std::move(captured);
			captured.clear();
			return result;
		}

		Vans::VansSceneDocument* document = nullptr;
		Vans::VansSceneEditService* edits = nullptr;

	private:
		std::vector<Vans::EditorAPI::ScenePropertyEdit> captured;
	};


    void TextureLightingContentOwnership()
    {
        VansRenderLightFrameData frame;
        VansRectLightGPU rect{}; rect.m_Position=glm::vec3(20,0,0); rect.m_Color=glm::vec3(1);
        rect.m_Intensity=1; rect.m_Range=3; rect.m_TextureSlot=7;
        frame.rectLights.push_back(rect); rect.m_Position.x=60; frame.rectLights.push_back(rect);
        VansPointLight point{}; point.m_Position=glm::vec3(-40,0,0); point.m_Color=glm::vec3(1);
        point.m_Intensity=1; point.m_Radius=2; frame.pointLights.push_back(point);
        VansDirectionalLightGPU sun{}; sun.m_Direction=glm::vec3(0,1,0); sun.m_Color=glm::vec3(1);
        sun.m_Intensity=1; frame.directionalLights.push_back(sun);
        VansGILightingChangeTracker tracker; tracker.Update(frame);
        VansGILightingContentChanges content; content.AddRectLayer(7,.02f);
        auto change=tracker.Update(frame,content);
        Check(!change.global && change.local && change.local->IntersectsProbe(glm::vec3(20,0,0),0) &&
            change.local->IntersectsProbe(glm::vec3(60,0,0),0) && !change.local->IntersectsProbe(glm::vec3(-40,0,0),0) &&
            std::abs(change.changeAmount-.02f)<1e-6f,"Shared video layer omitted a bound light or invalidated unrelated light bounds");
        Check(!tracker.Update(frame).Any(),"Texture content change was replayed without a new publication");
        content={}; content.AddRectLayer(0,1);
        Check(!tracker.Update(frame,content).Any(),"Rect light index was confused with the texture layer");
        const auto pointSlot=VansLightCookieOffset(1);
        content={}; content.AddCookie(pointSlot,.01f);
        Check(!tracker.Update(frame,content).Any(),"Disabled cookie content invalidated GI");
        frame.cookies.data[pointSlot].options.x=1; tracker.Update(frame);
        change=tracker.Update(frame,content);
        Check(!change.global && change.local && change.local->IntersectsProbe(glm::vec3(-40,0,0),0) &&
            std::abs(change.changeAmount-.01f)<1e-6f,"Same-GUID cookie resource publication was ignored");
        frame.cookies.data[0].options.x=1; tracker.Update(frame);
        content={}; content.AddCookie(0,.01f); change=tracker.Update(frame,content);
        Check(change.global && !change.local && std::abs(change.changeAmount-.01f)<1e-6f,"Directional texture content omitted global response");
        content={}; content.AddSurface(.002f); content.AddRectLayer(7,1); change=tracker.Update(frame,content);
        Check(change.global && change.local && change.changeAmount==1,"Small surface change masked an abrupt local texture change");
        content={}; content.AddSurface(.01f); content.AddSurface(.02f);
        Check(std::abs(tracker.Update(frame,content).changeAmount-.03f)<1e-6f,"Pending source publications did not accumulate");
        content.AddSurface(1); Check(content.surfaces==1,"Texture event accumulator exceeded its bounded range");
        auto invalid=frame; invalid.pointLights[0].m_Intensity=2;
        content.rectLayers[2]=std::numeric_limits<float>::quiet_NaN();
        bool rejected=false;try {tracker.Update(invalid,content);}catch(const std::invalid_argument&){rejected=true;}
        Check(rejected && !tracker.Update(frame).Any(),"Invalid texture content mutated committed lighting state");
        content={}; rejected=false;try {content.AddCookie(pointSlot,-.1f);}catch(const std::invalid_argument&){rejected=true;}
        Check(rejected && content.cookies[pointSlot]==0,"Invalid resource change mutated pending contents");
    }

    void TextureRadianceMeasurement()
    {
        using Vans::VansColorEncoding;
        Check(std::abs(Vans::DecodeColor8(128,VansColorEncoding::SRGB)-.2158605f)<.000001f,"sRGB midtone is not linearized");
        Check(std::abs(Vans::DecodeColor8(128,VansColorEncoding::Linear)-.5019608f)<.000001f,"Linear data was gamma corrected");
        Check(Vans::EncodeColor8(.5f,VansColorEncoding::SRGB)==188,"Half energy has the wrong sRGB encoding");
        for(auto encoding:{VansColorEncoding::Linear,VansColorEncoding::SRGB})
        {
            Check(Vans::EncodeColor8(-1,encoding)==0&&Vans::EncodeColor8(2,encoding)==255,"Color encoding did not clamp endpoints");
            for(int i=0;i<256;++i)Check(Vans::EncodeColor8(Vans::DecodeColor8(uint8_t(i),encoding),encoding)==i,"RGBA8 transfer function roundtrip lost a code value");
        }
        std::vector<uint8_t> first(16*16*4,128),second=first;
        Check(MeasureTextureRadianceChange(first,second,16,16,true)==0,"Repeated decoded frame changed radiance");
        Check(MeasureTextureRadianceChange({},second,16,16,true)==1,"First frame failed to establish content");
        for(size_t i=0;i<second.size();i+=4)second[i]=129;
        for(bool srgb:{false,true})
        {
            const float delta=MeasureTextureRadianceChange(first,second,16,16,srgb);
            Check(delta>0 && delta<.05f,"Small decoded-frame variation discarded accumulation");
        }
        second=first; second[0]=255;
        Check(MeasureTextureRadianceChange(first,second,16,16,true)>0,"Unsampled local change was lost");
        first.assign(first.size(),0);second.assign(second.size(),255);
        Check(MeasureTextureRadianceChange(first,second,16,16,true)==1,"Abrupt decoded-frame change retained stale light");
        bool rejected=false;try {MeasureTextureRadianceChange(first,second,16,15,true);}catch(const std::invalid_argument&){rejected=true;}
        Check(rejected,"Malformed decoded pixels were accepted");
        if(std::getenv("FOREST_GI_TEXTURE_BENCHMARK"))
        {
            for(const auto size:{std::pair<int,int>{1920,1080},{3840,2160}})
            {
                first.assign(size.first*size.second*4,128);second=first;float sum=0;
                const auto start=std::chrono::steady_clock::now();
                for(int i=0;i<128;++i)sum+=MeasureTextureRadianceChange(first,second,size.first,size.second,true);
                const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()/128;
                Check(sum==0,"Static benchmark changed lighting");
                std::cout<<"[GITextureBenchmark] width="<<size.first<<" height="<<size.second<<" identicalMeanMs="<<ms<<" frames=128\n";
            }
        }
    }

    void LightingResponseMagnitude()
    {
        VansRenderLightFrameData frame;
        VansPointLight point{}; point.m_Color=glm::vec3(1); point.m_Intensity=1; point.m_Radius=20;
        frame.pointLights.push_back(point);
        VansGILightingChangeTracker tracker; tracker.Update(frame);
        auto check=[&](float expected,const char* message)
        { const auto changed=tracker.Update(frame); Check(changed.Any() && (expected==.125f ? changed.changeAmount>0.0f && changed.changeAmount<.125f : std::abs(changed.changeAmount-expected)<1e-5f),message); };
        frame.pointLights[0].m_Intensity=1.01f; check(.125f,"Small intensity change discarded accumulation");
        frame.pointLights[0].m_Position.x=.02f; check(.125f,"Small light movement discarded accumulation");
        const auto slot=VansLightCookieOffset(1);
        frame.cookies.data[slot].options.x=1; check(1,"Cookie enable did not respond immediately");
        frame.cookies.data[slot].scaleOffset.z=.001f; check(.125f,"Continuous cookie scroll was treated as a discrete edit");
        frame.cookies.data[slot].worldToLight[3].x=.01f; check(.125f,"Continuous cookie projection was treated as a discrete edit");
        frame.cookies.textures[slot]="new-cookie"; check(1,"Cookie replacement did not respond immediately");
        frame.pointLights[0].m_IESProfileIndex=3; check(1,"IES replacement did not respond immediately");
        frame.pointLights[0].m_Intensity=0; check(1,"Light-off did not respond immediately");
        frame.pointLights[0].m_Intensity=1; check(1,"Light-on did not respond immediately");
        frame.pointLights[0].m_Color=glm::vec3(0,0,1); check(1,"Large chromatic change was masked by luminance");
        frame.pointLights[0].m_Position.x=20; check(1,"Light teleport retained old response");
        VansDirectionalLightGPU sun{}; sun.m_Color=glm::vec3(1); sun.m_Intensity=1; sun.m_Direction=glm::vec3(0,1,0);
        frame.directionalLights.push_back(sun); check(1,"Directional addition was treated as smooth motion");
        frame.directionalLights[0].m_Direction=glm::normalize(glm::vec3(.001f,1,0)); check(.125f,"Slow celestial motion discarded accumulation");
        frame.skyLighting.radianceScale=1; tracker.Update(frame);
        frame.skyLighting.radianceScale=1.001f; check(.125f,"Slow sky fade discarded accumulation");
        frame.skyLighting.radianceScale=0; check(1,"Sky-off retained old response");
        Check(!tracker.Update(frame).Any(),"Consumed response kept invalidating lighting");
        frame.skyLighting.contentIdentity = 1;
        check(1, "Replacing the sky resource at equal intensity failed to invalidate GI lighting");
        Check(!tracker.Update(frame).Any(), "Published sky content dirtied GI more than once");
    }

    void LightingChangeOwnership()
    {
        VansRenderLightFrameData frame;
        VansPointLight point{};
        point.m_Position = glm::vec3(0.0f);
        point.m_Color = glm::vec3(1.0f);
        point.m_Intensity = 1.0f;
        point.m_Radius = 2.0f;
        frame.pointLights.push_back(point);
        VansGILightingChangeTracker tracker;
        Check(!tracker.Update(frame).Any() && !tracker.Update(frame).Any(), "Initial or unchanged GI lighting invalidated history");
        frame.frameSequence = 1234.0f;
        frame.punctualShadowMapWidth = 2048;
        frame.pointLights[0].m_ShadowMetaIndex = 19;
        const size_t pointCookie = VansLightCookieOffset(1);
        frame.cookies.data[pointCookie].worldToLight[3].x = 12.0f;
        frame.cookies.textures[pointCookie] = "disabled-cookie";
        Check(!tracker.Update(frame).Any(), "Frame, shadow residency or disabled cookie dirtied GI");

        frame.pointLights[0].m_Position.x = 20.0f;
        auto moved = tracker.Update(frame);
        Check(!moved.global && moved.local && moved.local->IntersectsProbe(glm::vec3(-3,0,0), 1.0f) &&
            moved.local->IntersectsProbe(glm::vec3(23,0,0), 1.0f) &&
            !moved.local->IntersectsProbe(glm::vec3(30,0,0), 1.0f), "Moved light omitted old/new influence or dirtied a distant probe");
        Check(!tracker.Update(frame).Any(), "Consumed local change remained pending in tracker");
        frame.pointLights[0].m_IESProfileIndex = 4.0f;
        Check(tracker.Update(frame).local.has_value(), "Point IES change was ignored");
        frame.cookies.data[pointCookie].options.x = 1.0f;
        Check(tracker.Update(frame).local.has_value(), "Cookie enable was ignored");
        frame.cookies.textures[pointCookie] = "replacement-cookie";
        Check(tracker.Update(frame).local.has_value(), "Cookie texture change was ignored");
        frame.cookies.data[pointCookie].worldToLight[3].y = 2.0f;
        Check(tracker.Update(frame).local.has_value(), "Cookie projection change was ignored");
        frame.pointLights[0].m_Intensity = 0.0f;
        Check(tracker.Update(frame).local.has_value(), "Turning a light off retained stale radiance");
        frame.pointLights.clear();
        const auto removed = tracker.Update(frame);
        Check(removed.local && removed.local->IntersectsProbe(glm::vec3(20,0,0), 0.0f), "Removed light lost its previous influence");
        frame.pointLights.push_back(point);
        Check(tracker.Update(frame).local.has_value(), "Added light was ignored");

        VansSpotLight spot{};
        spot.m_Position = glm::vec3(50,0,0); spot.m_Direction = glm::vec3(0,-1,0);
        spot.m_Color = glm::vec3(1.0f); spot.m_Intensity = 1.0f; spot.m_Radius = 5.0f;
        frame.spotLights.push_back(spot);
        Check(tracker.Update(frame).local.has_value(), "Added spot light was ignored");
        frame.spotLights[0].m_OuterCutOff = 0.9f;
        Check(tracker.Update(frame).local.has_value(), "Spot cone change was ignored");
        frame.spotLights[0].m_IESIntensityScale = 2.0f;
        Check(tracker.Update(frame).local.has_value(), "Spot IES scale was ignored");
        VansRectLightGPU rect{};
        rect.m_Position = glm::vec3(100,0,0); rect.m_Range = 10.0f;
        rect.m_HalfWidth = 3.0f; rect.m_HalfHeight = 4.0f; rect.m_Intensity = 1.0f;
        rect.m_Color = glm::vec3(1.0f);
        frame.rectLights.push_back(rect);
        const auto addedRect = tracker.Update(frame);
        Check(addedRect.local && addedRect.local->IntersectsProbe(glm::vec3(115,0,0), 0.0f), "Rect influence omitted emitter extent");
        frame.rectLights[0].m_TextureSlot = 3.0f;
        Check(tracker.Update(frame).local.has_value(), "Rect emitter texture change was ignored");
        frame.rectLights[0].m_TexLodBias = 1.0f;
        Check(tracker.Update(frame).local.has_value(), "Rect texture LOD change was ignored");
        frame.rectLights[0].m_TwoSided = 1.0f;
        Check(tracker.Update(frame).local.has_value(), "Rect sidedness change was ignored");
        frame.rectLights[0].m_Intensity *= 0.5f;
        Check(tracker.Update(frame).local.has_value(), "Prepared Rect radiance change was ignored");

        VansDirectionalLightGPU directional{};
        directional.m_Direction = glm::vec3(0,1,0); directional.m_Color = glm::vec3(1.0f); directional.m_Intensity = 1.0f;
        frame.directionalLights.push_back(directional);
        Check(tracker.Update(frame).global, "Added directional light did not invalidate global radiance");
        frame.directionalLights[0].m_ShadowMatrix[0] = glm::mat4(2.0f);
        frame.directionalLights[0].m_CascadeSplits = glm::vec4(3.0f);
        Check(!tracker.Update(frame).Any(), "Camera-dependent directional shadows invalidated GI");
        frame.directionalLights[0].m_Direction = glm::vec3(1,0,0);
        Check(tracker.Update(frame).global, "Directional movement was ignored");
        frame.skyLighting.radianceScale = 2.0f;
        Check(tracker.Update(frame).global, "Sky radiance change was ignored");
        frame.cookies.data[0].options.x = 1.0f;
        Check(tracker.Update(frame).global, "Directional cookie change was ignored");
        frame.directionalLights.clear();
        Check(tracker.Update(frame).global, "Removed directional light retained global radiance");
        auto invalid = frame;
        invalid.pointLights.resize(VANS_MAX_POINT_LIGHTS + 1);
        bool rejected = false;
        try { tracker.Update(invalid); } catch (const std::invalid_argument&) { rejected = true; }
        Check(rejected && !tracker.Update(frame).Any(), "Invalid light frame changed committed tracker state");

    }

    void TracePolicyOwnership()
    {
        VansGISettings settings;
        settings.regions[0].trace = {79.0f, .25f, 2.0f};
        const auto trace = ResolveGIRegion(settings.regions[0]).trace;
        for (float spacing : {.125f, 4.0f, 64.0f})
        {
            auto region = settings.regions[0];
            region.probeSpacing = spacing;
            for (auto mode : {GIProbeRegionMode::RegularGrid, GIProbeRegionMode::Adaptive})
            {
                region.mode = mode;
                Check(GIProbeTraceSettingsEqual(ResolveGIRegion(region).trace, trace),
                    "Placement density or mode changed the explicit query policy");
            }
        }
        auto changed = settings;
        changed.regions[0].trace = {192.0f, 1.0f, 4.0f};
        Check(GISettingsResourceLayoutEquals(settings, changed), "Query policy rebuilt resource layout");
        auto scene = std::make_unique<VansScene>();
        scene->SetGISettings(settings);
        scene->ClearGIProbeResourcesDirty();
        scene->SetGISettings(changed);
        Check(!scene->AreGIProbeResourcesDirty() && GIProbeTraceSettingsEqual(scene->GetGISettings().regions[0].trace, changed.regions[0].trace),
            "Query edit did not preserve scene resource ownership");

    }

    void AmbientSkyBudgetOwnership()
    {
        VansGISettings settings;
        settings.ambientSkyCache.enabled = true;
        Check(settings.ambientSkyCache.cellUpdatesPerFrame == 22u,
            "Sky default changed the previous effective 132 directional queries");
        auto scene = std::make_unique<VansScene>();
        scene->SetGISettings(settings);
        scene->ClearGIProbeResourcesDirty();
        for (uint32_t cells : {1u, 22u, GIAmbientSkyCacheSettings::MaxCellUpdatesPerFrame})
        {
            auto edited = settings;
            edited.ambientSkyCache.cellUpdatesPerFrame = cells;
            scene->SetGISettings(edited);
            Check(GISettingsResourceLayoutEquals(settings, edited) && !scene->AreGIProbeResourcesDirty() &&
                scene->GetGISettings().ambientSkyCache.cellUpdatesPerFrame == cells,
                "Sky update budget recreated GI resources or lost the authored cell count");
        }
        auto resized = settings;
        resized.ambientSkyCache.gridSpacing *= 2.0f;
        Check(!GISettingsResourceLayoutEquals(settings, resized), "Sky spatial change failed to invalidate cache layout");
        auto normalized = settings.ambientSkyCache;
        normalized.cellUpdatesPerFrame = UINT32_MAX;
        NormalizeGIAmbientSkyCacheSettings(normalized);
        Check(normalized.cellUpdatesPerFrame == 43u, "Sky maximum changed the previous effective 258 directional queries");
        normalized.cellUpdatesPerFrame = 0;
        NormalizeGIAmbientSkyCacheSettings(normalized);
        Check(normalized.cellUpdatesPerFrame == 1u, "Sky minimum no longer updates one complete cell");
    }

    void ConfigurationOwnership(const Vans::VansSerializedValue& environment)
    {
        // 通过生产 API、文档编辑/保存与加载器验证，不复制一套设置投影。
        auto scene = std::make_unique<VansScene>();
        Vans::EditorAPI::EngineAPIImpl api(scene.get(), nullptr);
		CapturingSceneAuthoringHost authoring;
		api.BindSceneAuthoring(&authoring);
        struct Detach { Vans::EditorAPI::EngineAPIImpl& api; ~Detach() { api.BindSceneAuthoring(nullptr); api.BindRuntime(nullptr, nullptr); } } detach{api};
        VansGISettings initial;
        Check(initial.mode == VansGIMode::ClipmapDDGI,"Missing GI mode changed existing project behavior");
        initial.regions.resize(2);
        initial.regions[0].size = {13.2f, 8.1f, 6.7f}; initial.regions[0].probeSpacing = 1.25f;
        initial.regions[0].center = {-7,-11,3}; initial.regions[0].overrideGridDimensions = false;
        initial.regions[1].stableId = 8; initial.regions[1].name = "Authored explicit grid";
        initial.regions[1].overrideGridDimensions = true; initial.regions[1].gridDimensions = {9,10,11};
        initial.regions[1].probeSpacing = 2.5f; initial.regions[1].enabled = false;
        initial.regions[0].trace = {79.0f,.25f,1.0f};
        initial.regions[1].trace = {192.0f,1.0f,2.0f};
        scene->SetGISettings(initial);
        scene->ClearGIProbeResourcesDirty();
        api.SetGIProbeVisualization(true, true, 3);
        Check(scene->GetGISettings().showProbeGizmos && scene->GetGISettings().showProbeVolume &&
            scene->GetGISettings().gizmoStride == 3 && !scene->AreGIProbeResourcesDirty() &&
            GISettingsResourceLayoutEquals(initial, scene->GetGISettings()),
            "position display changed GI layout or requested resource recreation");
		Check(authoring.Take().empty() && !api.GetGIProbeDebugSnapshot(),
            "display controls staged a scene write or exposed positions before resources were ready");
        api.SetGIProbeVisualization(false, false, 0);
        Check(!scene->GetGISettings().showProbeGizmos && !scene->GetGISettings().showProbeVolume &&
            scene->GetGISettings().gizmoStride == 1 && !scene->AreGIProbeResourcesDirty(),
            "position display toggle or stride normalization failed");
        api.SaveReflectionProbeConfiguration();
		const auto reflectionEdits = authoring.Take();
        Check(reflectionEdits.size() == 1 && reflectionEdits[0].propertyPointer == "/settings/reflectionProbes",
            "reflection configuration saved outside the scene settings block");
        const auto& reflectionBefore = reflectionEdits[0].value;

        const auto directory = std::filesystem::temp_directory_path() /
            ("ForestGIConfig_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directory(directory);
        struct Cleanup
        {
            std::filesystem::path directory;
            ~Cleanup() { std::error_code error; std::filesystem::remove(directory / "Scene.json", error); std::filesystem::remove(directory, error); }
        } cleanup{directory};
        const auto path = directory / "Scene.json";
        auto fixture = nlohmann::json::parse(R"({"schemaVersion":2,"sceneGuid":"677b6e10-e731-4a26-b3a7-f15a42cd972b","name":"GI config contract","settings":{},"entities":[]})");
        const auto reflectionSettings = Vans::EncodeSerializedValueJson<nlohmann::json>(reflectionBefore);
        fixture["settings"]["reflectionProbes"] = reflectionSettings;
        fixture["settings"]["environment"] = Vans::EncodeSerializedValueJson<nlohmann::json>(environment);
        { std::ofstream output(path); output << fixture.dump(); }
        auto document = Vans::VansSceneDocumentLoader::Load(path);
        Check(bool(document), "GI save fixture failed to load");
        Vans::VansSceneEditService edits(*document.document);
		authoring.document = document.document.get();
		authoring.edits = &edits;
        for (bool enabled : {false, true, false})
        {
            const auto fingerprint = Vans::VansSceneDocumentLoader::Fingerprint(path);
            auto settings = api.GetGISettings();
            settings.mode = enabled ? VansGIMode::FixedWorldDDGI : VansGIMode::ClipmapDDGI;
            settings.fixedWorld.minProbeSpacing = 0.5f;
            settings.fixedWorld.levelCount = enabled ? 3u : 4u;
            settings.fixedWorld.residentPoolMiB = 384;
            settings.fixedWorld.skyTraceMaxDistance = enabled ? 2048.0f : 0.0f;
            Check(settings.maximumAmbientSkyCellUpdatesPerFrame == GIAmbientSkyCacheSettings::MaxCellUpdatesPerFrame,
                "Editor sky budget capacity diverged from the GI owner");
            settings.ambientSkyCache = {true, 6.0f, enabled ? 43u : 1u};
            settings.world.enabled=enabled;settings.world.voxelSize=.5f;settings.world.coverageDistance=128;
            settings.regions[1].worldOnly=true;
            settings.regions[1].followView=true;
            settings.world.extinctionScale=1.25f;settings.world.levelCount=4;settings.world.maxBricks=2048;settings.world.bricksPerFrame=32;settings.world.maxTraceSteps=384;
            settings.regions[0].mode = enabled ? Vans::EditorAPI::GIRegionPlacementMode::Adaptive : Vans::EditorAPI::GIRegionPlacementMode::Uniform;
            settings.regions[0].trace = {83.0f,.125f,1.5f};
            settings.placement.minProbeSpacing = 0.125f;
            settings.placement.maxProbeSpacing = 3.25f;
            settings.placement.parentProbeMaxSize = 2.75f;
            settings.placement.maxProbeUpdatesPerFrame = 777;
            settings.placement.maxRaysPerFrame = 23456;
            Check(api.ApplyGISettings(settings), "GI authoring settings Apply failed");
			Check(authoring.Take().empty(), "Apply GI implicitly staged a scene write");
            const auto& applied = scene->GetGISettings();
            Check(applied.mode == settings.mode,"GI mode did not reach the existing native owner");
            Check(applied.fixedWorld.skyTraceMaxDistance == settings.fixedWorld.skyTraceMaxDistance,
                "Sky trace limit did not reach native settings");
            Check(applied.ambientSkyCache.cellUpdatesPerFrame == settings.ambientSkyCache.cellUpdatesPerFrame &&
                applied.ambientSkyCache.enabled && applied.ambientSkyCache.gridSpacing == 6.0f,
                "Sky cell budget did not reach native settings");
            Check(applied.regions[0].trace.maxDistance == 83.0f && applied.regions[0].trace.minVoxelSize == .125f &&
                applied.regions[0].trace.scatterMinVoxelSize == 1.5f && applied.regions[1].trace.maxDistance == 192.0f &&
                applied.regions[1].trace.minVoxelSize == 1.0f && applied.regions[1].trace.scatterMinVoxelSize == 2.0f,
                "Independent regional trace settings were lost in the editor adapter");
            Check(applied.regions[1].worldOnly&&!applied.regions[0].worldOnly,"World region scope did not pass the editor API");
            Check(applied.regions[1].followView&&!applied.regions[0].followView,"Scrolling mode did not pass the editor API");
            Check(applied.world.enabled==enabled&&applied.world.voxelSize==.5f&&applied.world.coverageDistance==128&&applied.world.extinctionScale==1.25f&&
                applied.world.levelCount==4&&applied.world.maxBricks==2048&&applied.world.bricksPerFrame==32&&applied.world.maxTraceSteps==384,"World GI controls did not reach native settings");
            Check((applied.regions[0].mode == GIProbeRegionMode::Adaptive) == enabled && applied.placement.minProbeSpacing == 0.125f
                && applied.placement.maxProbeSpacing == 3.25f && applied.placement.parentProbeMaxSize == 2.75f
                && applied.placement.maxProbeUpdatesPerFrame == 777 && applied.placement.maxRaysPerFrame == 23456,
                "GI placement controls did not reach native settings");
            Check(!applied.regions[0].overrideGridDimensions && applied.regions[0].size == initial.regions[0].size
                && applied.regions[0].center == initial.regions[0].center && applied.regions[1].overrideGridDimensions
                && applied.regions[1].gridDimensions == initial.regions[1].gridDimensions && !applied.regions[1].enabled,
                "GI placement toggle modified the authored region definition");
            api.SaveGIConfiguration();
			const auto saved = authoring.Take();
            Check(saved.size() == 1 && saved[0].propertyPointer == "/settings/globalIllumination", "GI configuration save path is not loader-visible");
            Check(Vans::VansSceneDocumentLoader::Fingerprint(path) == fingerprint, "Apply or document staging wrote the file before Save Scene");
            const Vans::VansEditorAssetSaveOperations saveOperations;
            Check(bool(Vans::VansEditorAssetSaveService::Get().SaveSceneAndAssets(
                saveOperations, *document.document, {})), "explicit GI scene save failed");
            auto reloaded = Vans::VansSceneDocumentLoader::Load(path);
            Check(bool(reloaded), "saved GI document failed to reload");
            const auto json = Vans::EncodeSerializedValueJson<nlohmann::json>(reloaded.document->SerializedRootSnapshot());
            Check(!json["settings"]["globalIllumination"]["placement"].contains("enabled") &&
                json["settings"]["globalIllumination"]["regions"][0]["mode"] == (enabled ? "adaptive" : "uniform") &&
                json["settings"]["globalIllumination"]["regions"][1]["mode"] == "uniform",
                "Per-region placement was not saved as the only mode authority");
            Check(!json.contains("globalIllumination") && !json.contains("reflectionProbes")
                && json["settings"]["reflectionProbes"] == reflectionSettings, "GI save changed reflection settings or wrote a parallel root block");
            Vans::VansSceneRenderSettingsConfig config; std::string error;
            if (!Vans::VansSceneRenderSettingsConfigReader::Read(Vans::DecodeSerializedValueJson(json["settings"]), config, error))
                throw std::runtime_error("GI saved settings failed production decode: " + error);
            Check(config.globalIllumination.has_value(), "GI saved settings missing after production decode");
            const auto& decoded = *config.globalIllumination;
            Check(decoded.regions && decoded.regions->size() == 2, "Authored GI regions did not round trip");
            const auto& regions = *decoded.regions;
            Check(decoded.mode == VansGIModeName(settings.mode),"GI initialization mode did not round trip");
            Check(decoded.fixedWorldMinProbeSpacing == .5f && decoded.fixedWorldLevelCount == settings.fixedWorld.levelCount &&
                decoded.fixedWorldResidentPoolMiB == 384 && decoded.fixedWorldSkyTraceMaxDistance == settings.fixedWorld.skyTraceMaxDistance,
                "Fixed-world settings did not round trip");
            for (int invalid = 0; invalid < 22; ++invalid)
            {
                auto rejected = json["settings"];
                auto& gi = rejected["globalIllumination"];
                if (invalid == 0) gi["regions"][0]["mode"] = "unknown";
                if (invalid == 1) gi["regions"][0].erase("mode");
                if (invalid == 2) gi["placement"]["enabled"] = true;
                if (invalid == 3) { gi["regions"][0]["mode"] = "adaptive"; gi["regions"][0]["followView"] = true; }
                if (invalid == 4) gi["regions"][0].erase("trace");
                if (invalid == 5) gi["regions"][0]["maxRayDistance"] = 100;
                if (invalid == 6) gi["regions"][0]["trace"]["minVoxelSize"] = -1;
                if (invalid == 7) gi["regions"][0]["trace"].erase("scatterMinVoxelSize");
                if (invalid == 8) gi["regions"][0]["trace"]["maxDistance"] = 0;
                if (invalid == 9) gi["regions"][0]["trace"]["maxDistance"] = "invalid";
                if (invalid == 10) gi["ambientSkyCache"]["queriesPerFrame"] = 128;
                if (invalid == 11) gi["ambientSkyCache"].erase("cellUpdatesPerFrame");
                if (invalid == 12) gi["ambientSkyCache"]["cellUpdatesPerFrame"] = 0;
                if (invalid == 13) gi["ambientSkyCache"]["cellUpdatesPerFrame"] = -1;
                if (invalid == 14) gi["ambientSkyCache"]["cellUpdatesPerFrame"] = 1.5;
                if (invalid == 15) gi["ambientSkyCache"]["cellUpdatesPerFrame"] = uint64_t(UINT32_MAX) + 1;
                if (invalid == 16) gi["placement"]["maxProbeCount"] = 65536;
                if (invalid == 17) gi["mode"] = "unknown";
                if (invalid == 18) gi["mode"] = 1;
                if (invalid == 19) gi["fixedWorld"]["skyTraceMaxDistance"] = -1;
                if (invalid == 20) gi["fixedWorld"]["skyTraceMaxDistance"] = "invalid";
                if (invalid == 21) gi["regions"] = nlohmann::json::object();
                Vans::VansSceneRenderSettingsConfig rejectedConfig;
                Check(!Vans::VansSceneRenderSettingsConfigReader::Read(Vans::DecodeSerializedValueJson(rejected), rejectedConfig, error) && !error.empty(),
                    "Invalid or obsolete GI placement config was silently accepted");
            }
            Check(decoded.ambientSkyCache.cellUpdatesPerFrame == (enabled ? 43u : 1u) &&
                decoded.ambientSkyCache.enabled == true && decoded.ambientSkyCache.gridSpacing == 6.0f &&
                !json["settings"]["globalIllumination"]["ambientSkyCache"].contains("queriesPerFrame"),
                "Sky cell budget did not round trip through the sole current schema");
            Check(regions[0].trace.maxDistance == 83.0f && regions[0].trace.minVoxelSize == .125f &&
                regions[0].trace.scatterMinVoxelSize == 1.5f && regions[1].trace.maxDistance == 192.0f &&
                regions[1].trace.minVoxelSize == 1.0f && regions[1].trace.scatterMinVoxelSize == 2.0f &&
                !json["settings"]["globalIllumination"]["regions"][0].contains("maxRayDistance"),
                "Trace settings did not round trip through the current scene schema");
            Check(regions[1].worldOnly==true && regions[0].worldOnly==false,"World region scope lost during explicit save/reload");
            Check(regions[1].followView==true && regions[0].followView==false,"Scrolling mode lost during explicit save/reload");
            Check(decoded.world.enabled==enabled&&decoded.world.voxelSize==.5f&&decoded.world.coverageDistance==128&&decoded.world.extinctionScale==1.25f&&
                decoded.world.levelCount==4&&decoded.world.maxBricks==2048&&decoded.world.bricksPerFrame==32&&decoded.world.maxTraceSteps==384,"World GI settings lost values during explicit save/reload");
            Check((regions[0].mode == "adaptive") == enabled && decoded.placement.minProbeSpacing == 0.125f
                && decoded.placement.maxProbeSpacing == 3.25f && decoded.placement.parentProbeMaxSize == 2.75f
                && decoded.placement.maxProbeUpdatesPerFrame == 777 && decoded.placement.maxRaysPerFrame == 23456,
                "GI placement lost values during explicit save/reload");
            Check(regions[0].size.has_value() && !regions[0].gridDimensions.has_value()
                && regions[1].gridDimensions.has_value() && !regions[1].size.has_value()
                && regions[1].enabled == false, "saved derived grid replaced authored region mode");
            api.SaveReflectionProbeConfiguration();
			const auto reflectionAfter = authoring.Take();
            Check(reflectionAfter.size() == 1 && Vans::EncodeSerializedValueJson<nlohmann::json>(reflectionBefore)
                == Vans::EncodeSerializedValueJson<nlohmann::json>(reflectionAfter[0].value),
                "GI configuration changed reflection ownership");
        }
        auto empty = api.GetGISettings();
        empty.regions.clear();
        empty.selectedRegionIndex = 7;
        Check(api.ApplyGISettings(empty) && scene->GetGISettings().regions.empty() &&
            scene->GetGISettings().selectedRegionIndex == 0 &&
            BuildActiveGIRegionOrder(scene->GetGISettings()).empty(),
            "An explicit empty GI region array recreated a default probe region");
        api.SaveGIConfiguration();
        const auto saved = authoring.Take();
        Check(saved.size() == 1, "Empty GI region configuration did not stage a scene edit");
        auto gi = Vans::EncodeSerializedValueJson<nlohmann::json>(saved[0].value);
        Check(gi["regions"].is_array() && gi["regions"].empty(), "Empty GI region array was not stored");
        for (bool explicitRegions : {true, false})
        {
            if (!explicitRegions) gi.erase("regions");
            const auto settings = Vans::DecodeSerializedValueJson(nlohmann::json{
                {"environment", fixture["settings"]["environment"]}, {"globalIllumination", gi}});
            Vans::VansSceneRenderSettingsConfig config;
            std::string error;
            Check(Vans::VansSceneRenderSettingsConfigReader::Read(settings, config, error) &&
                config.globalIllumination &&
                config.globalIllumination->regions.has_value() == explicitRegions &&
                (!explicitRegions || config.globalIllumination->regions->empty()),
                "GI settings did not distinguish omitted regions from an explicit empty array");
        }
    }
}

bool TestGIProbeWorkContract(const Vans::VansSerializedValue& environment)
{
    try
    {
        FrameCostOwnership();
        QueueEpochOwnership();
        MemoryPublicationOwnership();
        WorkPublicationOwnership();
        TextureLightingContentOwnership(); TextureRadianceMeasurement(); ScreenLightingHistoryOwnership(); ReceiverGeometryOwnership(); LightingResponseMagnitude(); LightingChangeOwnership(); TracePolicyOwnership(); AmbientSkyBudgetOwnership(); ConfigurationOwnership(environment);
        std::cout << "[GIProbeWork] PASS: complete probe sequence, cost-aware budgets, native API controls, independent ownership and explicit save/reload\n";
        return true;
    }
    catch (const std::exception& error) { std::cerr << "[GIProbeWork] FAIL: " << error.what() << '\n'; return false; }
}
