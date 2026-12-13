#include "VansAudioTimelineIntegration.h"

#include "../VansAudioSourceBinding.h"
#include "../VansAudioVoice.h"
#include "../VansAudioManager.h"
#include "../../SceneRuntime/VansRuntimeComponentTypes.h"
#include "../../SceneRuntime/VansRuntimeWorld.h"
#include "../../SceneRuntime/Transform/VansTransformStore.h"
#include "../../TimelineRuntime/VansTimelineEvaluator.h"
#include "../../TimelineRuntime/VansTimelineModuleApplierState.h"
#include "../../TimelineRuntime/VansTimelinePropertyAccessRegistry.h"
#include "../../TimelineRuntime/VansTimelineSampleExtension.h"
#include "../../TimelineCore/VansTimelineTrackExtensionRegistry.h"

#include <algorithm>
#include <cmath>

namespace Vans
{
namespace
{
VansEngine::VansAudioSourceBinding* ResolveAudioBinding(
	VansRuntimeWorld& world,
	const VansResolvedTimelineTarget& target, VansComponentHandle* handle = nullptr)
{
	auto* storage = world.FindStorage<VansRuntimeAudioComponent>(
		VansRuntimeComponentType_Audio);
	if (!storage || !world.IsAlive(target.entity)) return nullptr;
	for (VansComponentHandle component : world.CollectComponentsOwnedBy(target.entity))
		if (component.typeId == VansRuntimeComponentType_Audio)
			if (const auto* audio = storage->Get(component))
			{
				if (handle) *handle = component;
				return audio->sourceBinding;
			}
	return nullptr;
}

VansEngine::VansAudioVoice* ResolveAudio(const VansTimelinePropertyAccessContext& context)
{
	auto* binding = context.world ? ResolveAudioBinding(*context.world, context.target) : nullptr;
	return binding ? binding->GetVoice() : nullptr;
}

#define VANS_AUDIO_FLOAT_PROPERTY(Name, Getter, Setter) \
	bool Read##Name(const VansTimelinePropertyAccessContext& context, VansTimelineValue& value, std::string& error) \
	{ auto* audio = ResolveAudio(context); if (!audio) { error = "Audio." #Name " requires a bound source"; return false; } value = static_cast<float>(audio->Getter()); return true; } \
	bool Write##Name(const VansTimelinePropertyAccessContext& context, const VansTimelineValue& value, std::string& error) \
	{ auto* audio = ResolveAudio(context); const auto* typed = std::get_if<float>(&value); if (!audio || !typed) { error = "Audio." #Name " target or value is invalid"; return false; } audio->Setter(*typed); return true; }

VANS_AUDIO_FLOAT_PROPERTY(Volume, GetVolume, SetVolume)
VANS_AUDIO_FLOAT_PROPERTY(Pitch, GetPitch, SetPitch)
VANS_AUDIO_FLOAT_PROPERTY(ReferenceDistance, GetRefDistance, SetRefDistance)
VANS_AUDIO_FLOAT_PROPERTY(MaxDistance, GetMaxDistance, SetMaxDistance)
VANS_AUDIO_FLOAT_PROPERTY(Rolloff, GetRolloff, SetRolloff)
VANS_AUDIO_FLOAT_PROPERTY(ReverbSend, GetReverbSend, SetReverbSend)
#undef VANS_AUDIO_FLOAT_PROPERTY

bool ReadAudioLoop(const VansTimelinePropertyAccessContext& context, VansTimelineValue& value, std::string& error)
{ auto* audio = ResolveAudio(context); if (!audio) { error = "Audio.Loop requires a bound source"; return false; } value = audio->GetLoop(); return true; }
bool WriteAudioLoop(const VansTimelinePropertyAccessContext& context, const VansTimelineValue& value, std::string& error)
{ auto* audio = ResolveAudio(context); const auto* typed = std::get_if<bool>(&value); if (!audio || !typed) { error = "Audio.Loop target or value is invalid"; return false; } audio->SetLoop(*typed); return true; }
bool ReadAudioSpatial(const VansTimelinePropertyAccessContext& context, VansTimelineValue& value, std::string& error)
{ auto* audio = ResolveAudio(context); if (!audio) { error = "Audio.Spatial requires a bound source"; return false; } value = audio->GetSpatial(); return true; }
bool WriteAudioSpatial(const VansTimelinePropertyAccessContext& context, const VansTimelineValue& value, std::string& error)
{ auto* audio = ResolveAudio(context); const auto* typed = std::get_if<bool>(&value); if (!audio || !typed) { error = "Audio.Spatial target or value is invalid"; return false; } audio->SetSpatial(*typed); return true; }
bool ReadAudioBus(const VansTimelinePropertyAccessContext& context, VansTimelineValue& value, std::string& error)
{ auto* audio = ResolveAudio(context); if (!audio) { error = "Audio.Bus requires a bound source"; return false; } value = audio->GetBusName(); return true; }
bool WriteAudioBus(const VansTimelinePropertyAccessContext& context, const VansTimelineValue& value, std::string& error)
{ auto* audio = ResolveAudio(context); const auto* typed = std::get_if<std::string>(&value); if (!audio || !typed) { error = "Audio.Bus target or value is invalid"; return false; } audio->SetBusName(*typed); return true; }

float Number(const VansTimelineValue* value, float fallback)
{
	if (!value) return fallback;
	if (const auto* number = std::get_if<float>(value)) return *number;
	if (const auto* number = std::get_if<double>(value)) return static_cast<float>(*number);
	if (const auto* number = std::get_if<std::int32_t>(value)) return static_cast<float>(*number);
	if (const auto* number = std::get_if<std::int64_t>(value)) return static_cast<float>(*number);
	return fallback;
}

class AudioTimelineApplier final : public IVansTimelineOutputApplier
{
public:
	AudioTimelineApplier(VansRuntimeWorld& world, VansEngine::VansAudioManager& audioManager)
		: m_World(world), m_AudioManager(audioManager) {}
	VansTimelineOutputTypeId OutputType() const override
	{
		return VansMakeStableId<VansTimelineOutputTypeTag>(std::string(TimelineNames::Audio) + ".Output");
	}
	std::string_view StableName() const override { return "Audio.AudioTimelineApplier"; }
	std::uint32_t PayloadSize() const override { return sizeof(VansTimelineSampleOutput); }
	std::uint32_t PayloadAlignment() const override { return alignof(VansTimelineSampleOutput); }
	VansTimelineApplyResult Apply(const VansTimelineApplyContext& context,
		const VansResolvedTimelineTarget& target, VansTimelineOutputPayloadView view) override
	{
		const VansTimelineSampleOutput* sample = view.As<VansTimelineSampleOutput>();
		if (!sample) return { VansTimelineApplyStatus::Failed, {}, "Audio output is invalid" };
		if (!context.section) return { VansTimelineApplyStatus::Failed, {}, "Audio section is unavailable" };
		const VansTimelineCompiledDataReader reader(context.timeline.CompiledBytes(), context.timeline.CompiledValues());
		const auto stringAt = [&](std::size_t slot, std::string fallback = {})
		{
			const VansTimelineValue* value = reader.ValueAt(context.section->extensionData, slot);
			const auto* text = value ? std::get_if<std::string>(value) : nullptr;
			return text ? *text : std::move(fallback);
		};
		VansEngine::VansAudioSourceBinding* boundSource = ResolveAudioBinding(m_World, target);
		const std::string sourceMode = stringAt(0, "SectionAsset");
		const std::string requestedSource = sourceMode == "SectionAsset" ? context.section->assetGuid
			: (boundSource ? boundSource->GetSourceName() : std::string{});
		if (requestedSource.empty() || !m_AudioManager.Get(requestedSource))
			return { VansTimelineApplyStatus::Failed, {}, "Audio section asset is not loaded" };
		const auto boolAt = [&](std::size_t slot, bool fallback)
		{
			const VansTimelineValue* value = reader.ValueAt(context.section->extensionData, slot);
			const auto* typed = value ? std::get_if<bool>(value) : nullptr;
			return typed ? *typed : fallback;
		};
		VansEngine::VansAudioOneShotRequest request;
		request.sourceName = requestedSource;
		request.volume = Number(reader.ValueAt(context.section->extensionData, 1), 1.0f);
		request.pitch = Number(reader.ValueAt(context.section->extensionData, 2), 1.0f);
		request.stereoPan = Number(reader.ValueAt(context.section->extensionData, 3), 0.0f);
		request.bus = stringAt(4, "SFX");
		request.spatial = boolAt(5, false);
		request.loop = boolAt(6, false);
		request.referenceDistance = Number(reader.ValueAt(context.section->extensionData, 7), 1.0f);
		request.maxDistance = Number(reader.ValueAt(context.section->extensionData, 8), 100.0f);
		request.rolloff = Number(reader.ValueAt(context.section->extensionData, 9), 1.0f);
		request.reverbSend = Number(reader.ValueAt(context.section->extensionData, 10), 0.0f);
		request.startSeconds = VansTimelineTime::TickToSeconds(sample->localTick, context.timeline.Timebase());
		if (request.spatial)
		{
			const auto* transformStorage = m_World.FindStorage<VansRuntimeTransformComponent>(
				VansRuntimeComponentType_Transform);
			if (transformStorage)
				for (VansComponentHandle component : m_World.CollectComponentsOwnedBy(target.entity))
					if (component.typeId == VansRuntimeComponentType_Transform)
						if (const auto* transform = transformStorage->Get(component))
							if (Vans::VansTransformStore::IsAllocated(transform->transformStoreId))
							{
								const auto& position = Vans::VansTransformStore::Read(transform->transformStoreId).m_Position;
								request.positionX = position.x; request.positionY = position.y; request.positionZ = position.z;
							}
		}
		return m_AudioManager.PlayOneShot(request).IsValid()
			? VansTimelineApplyResult{ VansTimelineApplyStatus::Applied }
			: VansTimelineApplyResult{ VansTimelineApplyStatus::Failed, {}, "Audio one-shot playback could not start" };
	}
	bool Restore(VansTimelineRestoreToken) override { return true; }
	void ReleaseWriter(VansTimelineWriterHandle) override {}
	void ReleaseAll() override {}
private:
	VansRuntimeWorld& m_World;
	VansEngine::VansAudioManager& m_AudioManager;
};

struct VansAudioClipRestoreState
{
	VansTimelineWriterHandle writer;
	VansComponentHandle component;
	std::string source;
	VansEngine::VansAudioProperties properties;
	double seconds = 0;
	bool playing = false;
	bool paused = false;
	bool hadVoice = false;
};

void RestoreClipProperties(VansEngine::VansAudioVoice& voice, const VansEngine::VansAudioProperties& properties)
{
	voice.SetVolume(properties.m_Volume);
	voice.SetPitch(properties.m_Pitch);
	voice.SetSpatial(properties.m_Spatial);
	voice.SetLoop(properties.m_Loop);
	voice.SetBusName(properties.m_BusName);
	voice.SetStereoPan(properties.m_StereoPan);
	voice.SetRefDistance(properties.m_RefDist);
	voice.SetMaxDistance(properties.m_MaxDist);
	voice.SetRolloff(properties.m_RollOff);
	voice.SetAttenuationMode(VansEngine::AudioAttenuationModeFromString(properties.m_AttenuationMode));
	voice.SetReverbSend(properties.m_ReverbSend);
	voice.SetLowpassHighFrequencyGain(properties.m_LowpassHighFrequencyGain);
}

// 对白借用场景 Audio 组件唯一的独立 Voice；不另建 Source 池或传输状态机。
class VansAudioClipTimelineApplier final : public IVansTimelineOutputApplier
{
public:
	explicit VansAudioClipTimelineApplier(VansRuntimeWorld& world) : m_World(world) {}
	VansTimelineOutputTypeId OutputType() const override
	{ return VansMakeStableId<VansTimelineOutputTypeTag>(std::string(TimelineNames::AudioClip) + ".Output"); }
	std::string_view StableName() const override { return "Audio.AudioClipTimelineApplier"; }
	std::uint32_t PayloadSize() const override { return sizeof(VansTimelineSampleOutput); }
	std::uint32_t PayloadAlignment() const override { return alignof(VansTimelineSampleOutput); }
	VansTimelineApplyResult Apply(const VansTimelineApplyContext& context,
		const VansResolvedTimelineTarget& target, VansTimelineOutputPayloadView view) override
	{
		const auto* sample = view.As<VansTimelineSampleOutput>();
		if (!sample || !context.section) return { VansTimelineApplyStatus::Failed, {}, "Audio Clip output is invalid" };
		if (!sample->active) return { VansTimelineApplyStatus::Ignored };
		VansComponentHandle component;
		auto* binding = ResolveAudioBinding(m_World, target, &component);
		if (!binding || context.section->assetGuid.empty())
			return { VansTimelineApplyStatus::Failed, {}, "Audio Clip requires an Audio component and section asset" };
		auto [restore, state] = m_State.Acquire(context.writer, [&]
		{
			VansAudioClipRestoreState captured;
			captured.writer = context.writer; captured.component = component;
			captured.source = binding->GetSourceName();
			if (const auto* voice = binding->GetVoice())
			{
				captured.hadVoice = true; captured.properties = voice->GetProperties();
				captured.seconds = voice->GetPlaybackOffsetSeconds();
				captured.playing = voice->IsPlaying(); captured.paused = voice->IsPaused();
			}
			return captured;
		});
		if (!state) return { VansTimelineApplyStatus::Failed, {}, "Audio Clip capture failed" };
		if (binding->GetSourceName() != context.section->assetGuid && !binding->SwitchSource(context.section->assetGuid))
			return { VansTimelineApplyStatus::Failed, {}, "Audio Clip source binding failed" };
		auto* voice = binding->GetVoice();
		if (!voice) return { VansTimelineApplyStatus::Failed, {}, "Audio Clip has no playback voice" };
		const VansTimelineCompiledDataReader reader(context.timeline.CompiledBytes(), context.timeline.CompiledValues());
		double gain = Number(reader.ValueAt(context.section->extensionData, 0), 1) * sample->weight;
		for (const auto& channel : context.section->channels)
			if (channel.name == "volume")
				if (const auto value = VansTimelineEvaluator::SampleChannel(channel, sample->localTick)) gain *= Number(&*value, 1);
		const auto* busValue = reader.ValueAt(context.section->extensionData, 1);
		if (const auto* bus = busValue ? std::get_if<std::string>(busValue) : nullptr) voice->SetBusName(*bus);
		const auto* spatial = reader.ValueAt(context.section->extensionData, 2);
		voice->SetSpatial(spatial && std::get_if<bool>(spatial) && *std::get_if<bool>(spatial));
		voice->SetVolume(static_cast<float>(std::max(0.0, gain)));
		voice->SetLoop(false);
		const double rate = context.playbackRate * context.section->playRate;
		const double seconds = std::max(0.0, VansTimelineTime::TickToSeconds(sample->localTick, context.timeline.Timebase()));
		bool forceSeek = sample->rebuild;
		if (context.playbackState == VansTimelinePlayerState::Playing && rate > 0)
		{
			voice->SetPitch(static_cast<float>(rate));
			if (!voice->IsPlaying())
			{
				if (voice->IsPaused()) voice->Resume(); else voice->Play();
				forceSeek = true;
			}
		}
		else
		{
			if (voice->IsPlaying()) voice->Pause();
			forceSeek = true;
		}
		// 连续播放由 Voice 传输；时钟跳转或明显漂移时才同步位置，避免逐帧重启音频。
		constexpr double driftToleranceSeconds = 1.0 / 30.0;
		if ((forceSeek || std::abs(voice->GetPlaybackOffsetSeconds() - seconds) > driftToleranceSeconds) && !voice->Seek(seconds))
			return { VansTimelineApplyStatus::Failed, {}, "Audio Clip seek failed" };
		return { VansTimelineApplyStatus::Applied, { restore, {}, {},
			{ VansStableHash64("Audio.SourceBinding"), VansStableHash64(std::to_string(component.index) + "#" + std::to_string(component.generation)) } } };
	}
	bool Restore(VansTimelineRestoreToken token) override
	{
		auto* state = m_State.Resolve(token.handle);
		if (!state) return false;
		auto* storage = m_World.FindStorage<VansRuntimeAudioComponent>(VansRuntimeComponentType_Audio);
		auto* component = storage ? storage->Get(state->component) : nullptr;
		auto* binding = component ? component->sourceBinding : nullptr;
		bool restored = true;
		if (binding)
		{
			if (binding->GetSourceName() != state->source) restored = binding->SwitchSource(state->source);
			if (restored)
				if (auto* voice = binding->GetVoice())
				{
					voice->Stop();
					if (state->hadVoice)
					{
						RestoreClipProperties(*voice, state->properties);
						if (state->playing || state->paused) voice->Play();
						if (state->paused) voice->Pause();
						restored = voice->Seek(state->seconds);
					}
				}
		}
		return m_State.Release(token.handle) && restored;
	}
	void ReleaseWriter(VansTimelineWriterHandle writer) override { m_State.ReleaseWriter(writer); }
	void ReleaseAll() override { m_State.Clear(); }
private:
	VansRuntimeWorld& m_World;
	VansTimelineModuleApplierState<VansAudioClipRestoreState> m_State;
};

void EvaluateAudioOneShot(VansTimelineExtensionEvaluationContext& context)
{
	if (!context.section) return;
	const bool discontinuous = context.traversal.reason == VansTimelineEvaluationReason::Jump ||
		context.traversal.reason == VansTimelineEvaluationReason::Scrub ||
		context.traversal.reason == VansTimelineEvaluationReason::Step || context.traversal.discontinuity;
	if (discontinuous || !VansTimelineEvaluator::Crossed(
		context.traversal, context.section->startTick)) return;
	VansTimelineSampleOutput payload;
	payload.timelineTick = context.traversal.currentTick;
	payload.localTick = context.section->sourceInTick;
	payload.loopIteration = context.traversal.loopIteration;
	payload.direction = static_cast<std::int8_t>(context.traversal.playbackDirection);
	payload.active = true;
	payload.entered = true;
	context.Emit(context.track.outputTypeId, VansInvalidTimelineRegistrySlot,
		payload, context.section->id, context.section->completionMode);
	context.outputs.back().retainsPreAnimatedState = false;
}
}

bool VansRegisterAudioTimelinePropertyAccessors(
	VansTimelinePropertyAccessRegistry& registry,
	std::string& error)
{
	auto add = [&](std::string name, VansTimelineValueType type,
		VansTimelinePropertyReadFn read, VansTimelinePropertyWriteFn write)
	{
		VansTimelinePropertyAccessDescriptor descriptor;
		descriptor.id = VansMakeStableId<VansTimelinePropertyAccessTag>(name);
		descriptor.stableName = std::move(name); descriptor.componentTypeId = VansRuntimeComponentType_Audio;
		descriptor.valueType = type; descriptor.read = read; descriptor.write = write;
		return registry.Register(std::move(descriptor), error);
	};
	return add("Audio.Volume", VansTimelineValueType::Float, ReadVolume, WriteVolume) &&
		add("Audio.Pitch", VansTimelineValueType::Float, ReadPitch, WritePitch) &&
		add("Audio.ReferenceDistance", VansTimelineValueType::Float, ReadReferenceDistance, WriteReferenceDistance) &&
		add("Audio.MaxDistance", VansTimelineValueType::Float, ReadMaxDistance, WriteMaxDistance) &&
		add("Audio.Rolloff", VansTimelineValueType::Float, ReadRolloff, WriteRolloff) &&
		add("Audio.ReverbSend", VansTimelineValueType::Float, ReadReverbSend, WriteReverbSend) &&
		add("Audio.Loop", VansTimelineValueType::Bool, ReadAudioLoop, WriteAudioLoop) &&
		add("Audio.Spatial", VansTimelineValueType::Bool, ReadAudioSpatial, WriteAudioSpatial) &&
		add("Audio.Bus", VansTimelineValueType::String, ReadAudioBus, WriteAudioBus);
}

bool VansRegisterAudioTimelineIntegration(
	VansRuntimeWorld& world,
	VansEngine::VansAudioManager& audioManager,
	VansTimelineApplierRegistry& registry,
	std::string& error)
{
	return registry.Register(std::make_shared<AudioTimelineApplier>(world, audioManager), error) &&
		registry.Register(std::make_shared<VansAudioClipTimelineApplier>(world), error);
}

bool VansRegisterAudioTimelineExtensions(
	VansTimelineTrackExtensionRegistry& registry,
	std::string& error)
{
	using F = VansTimelineValueType;
	auto descriptor = VansMakeTimelinePointExtension(
		TimelineNames::Audio, "Audio", "Media", VansTimelineEvaluationPhase::PostScript,
		VansTimelineBindingRequirement::Required,
		{ { VansMakeTimelineSourceField("sourceMode", F::Enum, std::string("SectionAsset"), false,
				{ "SectionAsset", "BoundSource" }),
			VansMakeTimelineSourceField("volume", F::Float, 1.0f),
			VansMakeTimelineSourceField("pitch", F::Float, 1.0f),
			VansMakeTimelineSourceField("stereoPan", F::Float, 0.0f),
			VansMakeTimelineSourceField("bus", F::String, std::string("SFX")),
			VansMakeTimelineSourceField("spatial", F::Bool, false),
			VansMakeTimelineSourceField("loop", F::Bool, false),
			VansMakeTimelineSourceField("referenceDistance", F::Float, 1.0f),
			VansMakeTimelineSourceField("maxDistance", F::Float, 100.0f),
			VansMakeTimelineSourceField("rolloff", F::Float, 1.0f),
			VansMakeTimelineSourceField("reverbSend", F::Float, 0.0f) },
			{}, false, false });
	descriptor.evaluate = EvaluateAudioOneShot;
	descriptor.sectionAssetKind = "Audio";
	if (!registry.Register(std::move(descriptor), error)) return false;
	auto clip = VansMakeTimelineSampleExtension(TimelineNames::AudioClip, "Audio Clip", "Media",
		VansTimelineEvaluationPhase::PostScript, VansTimelineBindingRequirement::Required,
		VansTimelineTrackFlags::Continuous | VansTimelineTrackFlags::SupportsSections |
		VansTimelineTrackFlags::SeekRebuildable | VansTimelineTrackFlags::Reversible |
		VansTimelineTrackFlags::SupportsChannels,
		{ { VansMakeTimelineSourceField("volume", F::Float, 1.0f),
			VansMakeTimelineSourceField("bus", F::String, std::string("Voice")),
			VansMakeTimelineSourceField("spatial", F::Bool, false) },
			{ VansMakeTimelineChannelSchema("volume", F::Float) }, false, false });
	clip.sectionAssetKind = "Audio";
	return registry.Register(std::move(clip), error);
}
}
