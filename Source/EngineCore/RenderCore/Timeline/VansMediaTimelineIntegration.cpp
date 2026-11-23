#include "VansMediaTimelineIntegration.h"

#include "../VansVideoManager.h"
#include "../VulkanCore/VansVideoTexture.h"
#include "../../SceneRuntime/VansRuntimeComponentTypes.h"
#include "../../SceneRuntime/VansRuntimeWorld.h"
#include "../../TimelineCore/VansTimelineTrackExtensionRegistry.h"
#include "../../TimelineRuntime/VansTimelineModuleApplierState.h"
#include "../../TimelineRuntime/VansTimelineSampleExtension.h"

#include <algorithm>
#include <cmath>

namespace VansGraphics
{
namespace
{
const std::string& ResolveAssetGuid(Vans::VansRuntimeWorld& world,
	const Vans::VansResolvedTimelineTarget& target, const std::string& sectionAssetGuid)
{
	const auto* storage = world.FindStorage<Vans::VansRuntimeVideoComponent>(
		Vans::VansRuntimeComponentType_Video);
	if (storage)
		if (const auto* runtime = storage->Get(
			world.FindComponentOwnedBy(target.entity, Vans::VansRuntimeComponentType_Video)))
			if (!runtime->assetGuid.empty()) return runtime->assetGuid;
	return sectionAssetGuid;
}

bool IsTimelineClock(const Vans::VansTimelineApplyContext& context)
{
	const Vans::VansTimelineCompiledDataReader reader(
		context.timeline.CompiledBytes(), context.timeline.CompiledValues());
	const auto* value = reader.ValueAt(context.section->extensionData, 0);
	const auto* mode = value ? std::get_if<std::string>(value) : nullptr;
	return mode && *mode == "TimelineClock";
}

struct MediaRestoreState
{
	Vans::VansTimelineWriterHandle writer;
	std::string assetGuid;
	std::uint64_t resourceId = 0;
	bool playing = false;
	double time = 0.0;
	double rate = 1.0;
};

class MediaTimelineApplier final : public Vans::IVansTimelineOutputApplier
{
public:
	MediaTimelineApplier(Vans::VansRuntimeWorld& world, VansVideoManager& manager)
		: m_World(world), m_Manager(manager) {}
	Vans::VansTimelineOutputTypeId OutputType() const override
	{ return Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(std::string(Vans::TimelineNames::Media) + ".Output"); }
	std::string_view StableName() const override { return "Render.MediaTimelineApplier"; }
	std::uint32_t PayloadSize() const override { return sizeof(Vans::VansTimelineSampleOutput); }
	std::uint32_t PayloadAlignment() const override { return alignof(Vans::VansTimelineSampleOutput); }
	Vans::VansTimelineApplyResult Apply(const Vans::VansTimelineApplyContext& context,
		const Vans::VansResolvedTimelineTarget& target, Vans::VansTimelineOutputPayloadView view) override
	{
		const auto* sample = view.As<Vans::VansTimelineSampleOutput>();
		if (!sample) return { Vans::VansTimelineApplyStatus::Failed, {}, "Media output is invalid" };
		if (!sample->active) return { Vans::VansTimelineApplyStatus::Ignored };
		if (!context.section) return { Vans::VansTimelineApplyStatus::Failed, {}, "Media section is unavailable" };
		const auto& assetGuid = ResolveAssetGuid(m_World, target, context.section->assetGuid);
		auto* video = m_Manager.GetByAssetGuid(assetGuid);
		if (!video || !video->IsReady())
			return { Vans::VansTimelineApplyStatus::Failed, {}, "Media video is unavailable" };
		const bool timelineClock = IsTimelineClock(context);
		if (context.section->reverse)
			return { Vans::VansTimelineApplyStatus::Failed, {}, "Media reverse sections are unavailable" };

		const std::uint64_t resourceId = video->GetResourceId();
		const std::uint64_t writerKey = Vans::VansTimelineHandleKey(context.writer);
		auto writer = m_ByWriter.find(writerKey);
		Vans::VansTimelineRestoreHandle restore;
		if (writer != m_ByWriter.end())
			for (const auto handle : writer->second)
				if (m_States.Resolve(handle)->resourceId == resourceId)
				{
					restore = handle;
					break;
				}
		const bool capture = !restore.IsValid();
		MediaRestoreState previous;
		if (capture)
			previous = { context.writer, assetGuid, resourceId, video->IsPlaying(),
				video->GetSourcePosition(), video->GetPlaybackRate() };
		const double seconds = Vans::VansTimelineTime::TickToSeconds(sample->localTick, context.timeline.Timebase());
		if (timelineClock)
		{
			if (!video->RequestSampleAt(seconds))
				return { Vans::VansTimelineApplyStatus::Failed, {}, "Media sample request failed" };
		}
		else
		{
			if ((capture || sample->entered || sample->rebuild) && !video->Seek(seconds))
				return { Vans::VansTimelineApplyStatus::Failed, {}, "Media section start seek failed" };
			video->SetPlaybackRate(std::abs(context.section->playRate));
			if (capture || sample->entered || sample->rebuild || !video->IsFinished())
				video->Play();
		}
		if (capture)
		{
			restore = m_States.Emplace(std::move(previous));
			m_ByWriter[writerKey].push_back(restore);
		}
		return { Vans::VansTimelineApplyStatus::Applied,
			{ restore, {}, {}, { Vans::VansStableHash64("Media.Video"), resourceId } } };
	}
	bool Restore(Vans::VansTimelineRestoreToken token) override
	{
		const auto* state = m_States.Resolve(token.handle);
		if (!state) return false;
		auto* video = m_Manager.GetByAssetGuid(state->assetGuid);
		bool restored = true;
		if (video && video->GetResourceId() == state->resourceId)
		{
			video->SetPlaybackRate(state->rate);
			if (state->playing)
			{
				restored = video->Seek(state->time);
				if (restored) video->Play();
			}
			else
				restored = video->RequestSampleAt(state->time);
		}
		Discard(token);
		return restored;
	}
	void Discard(Vans::VansTimelineRestoreToken token) override
	{
		const auto* state = m_States.Resolve(token.handle);
		if (!state) return;
		const auto writer = m_ByWriter.find(Vans::VansTimelineHandleKey(state->writer));
		auto& handles = writer->second;
		handles.erase(std::remove(handles.begin(), handles.end(), token.handle), handles.end());
		if (writer->second.empty()) m_ByWriter.erase(writer);
		m_States.Release(token.handle);
	}
	void ReleaseWriter(Vans::VansTimelineWriterHandle writer) override
	{
		const auto handles = m_ByWriter.find(Vans::VansTimelineHandleKey(writer));
		if (handles == m_ByWriter.end()) return;
		for (const auto handle : handles->second) m_States.Release(handle);
		m_ByWriter.erase(handles);
	}
	void ReleaseAll() override
	{
		m_States.Clear();
		m_ByWriter.clear();
	}
private:
	Vans::VansRuntimeWorld& m_World;
	VansVideoManager& m_Manager;
	Vans::VansGenerationPool<MediaRestoreState> m_States;
	std::unordered_map<std::uint64_t, std::vector<Vans::VansTimelineRestoreHandle>> m_ByWriter;
};
}

bool VansRegisterMediaTimelineExtensions(Vans::VansTimelineTrackExtensionRegistry& registry, std::string& error)
{
	using F = Vans::VansTimelineValueType;
	auto descriptor = Vans::VansMakeTimelineSampleExtension(
		Vans::TimelineNames::Media, "Media", "Media", Vans::VansTimelineEvaluationPhase::PostScript,
		Vans::VansTimelineBindingRequirement::Required,
		Vans::VansTimelineTrackFlags::Continuous | Vans::VansTimelineTrackFlags::SupportsSections |
			Vans::VansTimelineTrackFlags::SeekRebuildable | Vans::VansTimelineTrackFlags::Reversible |
			Vans::VansTimelineTrackFlags::Deterministic,
		{ { Vans::VansMakeTimelineSourceField("syncMode", F::Enum, std::string("TimelineClock"), false,
				{ "TimelineClock", "FreeRun" }) }, {}, false, false });
	descriptor.sectionAssetKind = "Video";
	return registry.Register(std::move(descriptor), error);
}

bool VansRegisterMediaTimelineIntegration(Vans::VansRuntimeWorld& world, VansVideoManager& manager,
	Vans::VansTimelineApplierRegistry& registry, std::string& error)
{
	return registry.Register(std::make_shared<MediaTimelineApplier>(world, manager), error);
}
}
