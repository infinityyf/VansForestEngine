#include "TimelineRefactorContractTests.h"

#include "../EngineCore/TimelineCore/VansTimelineCompiler.h"
#include "../EngineCore/TimelineCore/VansTimelineDependencyBuilder.h"
#include "../EngineCore/TimelineCore/VansTimelinePayloadSchemaRegistry.h"
#include "../EngineCore/TimelineCore/VansTimelineSerialization.h"
#include "../EngineCore/TimelineCore/VansTimelineTrackExtensionRegistry.h"
#include "../EngineCore/TimelineRuntime/VansTimelineApplierRegistry.h"
#include "../EngineCore/TimelineRuntime/VansTimelineBuiltInRegistry.h"
#include "../EngineCore/TimelineRuntime/VansTimelineClockRegistry.h"
#include "../EngineCore/TimelineRuntime/VansTimelineEvaluator.h"
#include "../EngineCore/TimelineRuntime/VansTimelineModuleApplierState.h"
#include "../EngineCore/TimelineRuntime/VansTimelinePreAnimatedState.h"
#include "../EngineCore/TimelineRuntime/VansTimelinePropertyAccessRegistry.h"
#include "../EngineCore/TimelineRuntime/VansTimelineRuntimeSystem.h"
#include "../EngineCore/TimelineRuntime/VansTimelineSessionService.h"
#include "../EngineCore/TimelineRuntime/VansTimelineSampleExtension.h"
#include "../EngineCore/Timeline/VansEngineTimelineRegistry.h"
#include "../EngineCore/TimelineRuntime/Events/VansTimelineRuntimeEvents.h"
#include "../EngineCore/EventCore/VansEventBus.h"
#include "../EngineCore/SceneCore/VansSceneSchema.h"
#include "../EngineCore/SceneRuntime/Timeline/VansPropertyTimelineIntegration.h"
#include "../EngineCore/SceneRuntime/Timeline/VansTransformTimelineAccess.h"
#include "../EngineCore/SceneRuntime/VansRuntimeComponentTypes.h"
#include "../EngineCore/SceneRuntime/VansRuntimeWorld.h"
#include "../EngineCore/SceneRuntime/Transform/VansTransformStore.h"
#include "../EngineCore/EditorCore/Timeline/VansTimelineTrackDescriptorRegistry.h"
#include "../EngineCore/EditorCore/Timeline/VansTimelineEditService.h"
#include "../EngineCore/AuthoringCore/VansAssetDocumentRegistry.h"
#include "../EngineCore/AssetCore/Storage/VansFileStorage.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../EngineCore/AudioCore/Timeline/VansAudioTimelineIntegration.h"
#include "../EngineCore/AudioCore/VansAudioManager.h"

#include <cmath>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <nlohmann/json.hpp>

namespace
{
bool ExpectTimeline(bool value, const char* message)
{
	if (!value) std::cerr << "[TimelineRefactor] " << message << '\n';
	return value;
}

Vans::VansEngineTimelineCatalog TimelineCatalog()
{
	const Vans::VansEngineTimelineCatalog catalog = Vans::VansGetEngineTimelineCatalog();
	if (!catalog) std::cerr << "[TimelineRefactor] " << catalog.error << '\n';
	return catalog;
}

Vans::VansTimelineAsset MakeProbeAsset(std::string_view typeName = Vans::TimelineNames::Transform)
{
	Vans::VansTimelineAsset asset;
	asset.durationTicks = 1000;
	asset.playbackRange = { 0, 1000 };
	asset.workRange = asset.playbackRange;
	Vans::VansTimelineBinding binding;
	binding.id = "probe-binding";
	binding.stableId = Vans::VansMakeStableId<Vans::VansTimelineBindingTag>(binding.id);
	binding.targetGuid = "probe-entity";
	asset.bindings.push_back(binding);
	Vans::VansTimelineTrack track;
	track.id = "probe-track";
	track.type = Vans::VansTimelineTrackTypeRef::FromName(std::string(typeName));
	track.bindingId = binding.id;
	track.extensionData = Vans::VansSerializedValue::Object({});
	Vans::VansTimelineSection section;
	section.id = "probe-section";
	section.durationTicks = 1000;
	section.sourceOutTick = 1000;
	Vans::VansTimelineChannel channel;
	channel.id = "probe-channel";
	channel.name = "position";
	channel.type = Vans::VansTimelineValueType::Vec3;
	channel.keys.push_back({ "probe-key", 0, Vans::VansTimelineVec3{ { 1.0, 2.0, 3.0 } },
		Vans::VansTimelineInterpolation::Constant });
	section.channels.push_back(std::move(channel));
	track.sections.push_back(std::move(section));
	asset.tracks.push_back(std::move(track));
	return asset;
}

class ProbeSampleApplier final : public Vans::IVansTimelineOutputApplier
{
public:
	struct State { Vans::VansTimelineWriterHandle writer; double previous = 0.0; };

	Vans::VansTimelineOutputTypeId OutputType() const override { return m_Type; }
	std::string_view StableName() const override { return "Test.SampleOutput"; }
	std::uint32_t PayloadSize() const override { return sizeof(Vans::VansTimelineSampleOutput); }
	std::uint32_t PayloadAlignment() const override { return alignof(Vans::VansTimelineSampleOutput); }
	Vans::VansTimelineApplyResult Apply(const Vans::VansTimelineApplyContext& context,
		const Vans::VansResolvedTimelineTarget& target, Vans::VansTimelineOutputPayloadView payload) override
	{
		const auto* sample = payload.As<Vans::VansTimelineSampleOutput>();
		if (!sample) return { Vans::VansTimelineApplyStatus::Failed, {}, "invalid payload" };
		if (!sample->active) return { Vans::VansTimelineApplyStatus::Ignored };
		if (failApply || (!failTrackId.empty() && context.track.id == failTrackId))
			return { Vans::VansTimelineApplyStatus::Failed, {}, "requested probe failure" };
		const auto [handle, state] = m_States.Acquire(context.writer, [&]
		{ return State{ context.writer, value }; });
		value = sample->weight;
		lastTarget = target.object;
		lastEditorPreview = context.editorPreview;
		++applyCount;
		return { Vans::VansTimelineApplyStatus::Applied, { handle, {}, {}, resource } };
	}
	bool Restore(Vans::VansTimelineRestoreToken token) override
	{
		State* state = m_States.Resolve(token.handle);
		if (!state) return false;
		value = state->previous;
		++restoreCount;
		return m_States.Release(token.handle);
	}
	void DeactivateWriter(Vans::VansTimelineWriterHandle) override { ++deactivateCount; }
	void ReleaseWriter(Vans::VansTimelineWriterHandle writer) override { m_States.ReleaseWriter(writer); }
	void ReleaseAll() override { m_States.Clear(); }
	Vans::VansTimelineRestoreToken Capture(
		Vans::VansTimelineWriterHandle writer,
		double next,
		Vans::VansTimelineResourceId resource)
	{
		const auto [handle, state] = m_States.Acquire(writer, [&]
		{ return State{ writer, value }; });
		(void)state;
		value = next;
		return { handle, {}, writer, resource };
	}

	Vans::VansTimelineOutputTypeId m_Type;
	double value = 0.0;
	int applyCount = 0;
	int restoreCount = 0;
	int deactivateCount = 0;
	bool failApply = false;
	std::string failTrackId;
	Vans::VansTimelineResourceId resource;
	Vans::VansGenerationHandle lastTarget;
	bool lastEditorPreview = false;

private:
	Vans::VansTimelineModuleApplierState<State> m_States;
};

class ProbePointApplier final : public Vans::IVansTimelineOutputApplier
{
public:
	Vans::VansTimelineOutputTypeId OutputType() const override { return type; }
	std::string_view StableName() const override { return "Test.PointOutput"; }
	std::uint32_t PayloadSize() const override { return sizeof(Vans::VansTimelineSampleOutput); }
	std::uint32_t PayloadAlignment() const override { return alignof(Vans::VansTimelineSampleOutput); }
	Vans::VansTimelineApplyResult Apply(const Vans::VansTimelineApplyContext&,
		const Vans::VansResolvedTimelineTarget&, Vans::VansTimelineOutputPayloadView payload) override
	{
		const auto* sample = payload.As<Vans::VansTimelineSampleOutput>();
		if (!sample || !sample->entered)
			return { Vans::VansTimelineApplyStatus::Failed, {}, "point payload is invalid" };
		++applyCount;
		return { Vans::VansTimelineApplyStatus::Applied };
	}
	bool Restore(Vans::VansTimelineRestoreToken) override { return false; }
	void ReleaseWriter(Vans::VansTimelineWriterHandle) override { ++releaseCount; }
	void ReleaseAll() override {}
	Vans::VansTimelineOutputTypeId type;
	int applyCount = 0;
	int releaseCount = 0;
};

struct ParameterCurveCompiled
{
	std::uint32_t parameterSlot = UINT32_MAX;
};

struct ParameterCurveOutput
{
	Vans::VansGenerationHandle target;
	float value = 0.0f;
};

bool CompileParameterCurve(
	const Vans::VansTimelineExtensionCompileContext& context,
	const Vans::VansTimelineTrack& track,
	const Vans::VansTimelineSourceSchema& schema,
	Vans::VansTimelineCompiledDataWriter& writer,
	Vans::VansTimelineCompiledDataView& trackData,
	std::vector<Vans::VansTimelineCompiledDataView>& sectionData,
	Vans::VansTimelineDiagnostics& diagnostics)
{
	Vans::VansTimelineCompiledDataView ignored;
	std::vector<Vans::VansTimelineCompiledDataView> ignoredSections;
	if (!Vans::VansCompileTimelineExtensionSchema(context, track, schema, writer,
		ignored, ignoredSections, diagnostics)) return false;
	const Vans::VansSerializedValue* field =
		Vans::VansTimelineFindSourceField(track.extensionData, "parameterId");
	if (!field || field->kind != Vans::VansSerializedValue::Kind::Int) return false;
	const std::uint32_t slot = context.ParameterSlot(
		Vans::VansTimelineParameterId{ static_cast<std::uint64_t>(field->intValue) });
	if (slot == UINT32_MAX)
	{
		diagnostics.push_back({ Vans::VansTimelineDiagnosticSeverity::Error,
			"Timeline.ParameterMissing", {}, track.id, "parameterId",
			"Synthetic parameter extension references an unknown ParameterId" });
		return false;
	}
	trackData = writer.Write(ParameterCurveCompiled{ slot });
	sectionData.assign(track.sections.size(), trackData);
	return true;
}

void EvaluateParameterCurve(Vans::VansTimelineExtensionEvaluationContext& context)
{
	if (!context.section || !Vans::VansTimelineEvaluator::IsInside(
		*context.section, context.traversal.currentTick)) return;
	const auto* compiled = context.compiledData.Read<ParameterCurveCompiled>(
		context.track.extensionData);
	const Vans::VansTimelineValue* parameter = compiled
		? context.parameters.Get(compiled->parameterSlot) : nullptr;
	const auto* base = parameter ? std::get_if<float>(parameter) : nullptr;
	if (!base) return;
	float sampled = 1.0f;
	if (!context.section->channels.empty())
		if (const auto value = Vans::VansTimelineEvaluator::SampleChannel(
			context.section->channels.front(), context.traversal.currentTick - context.section->startTick))
			if (const auto* typed = std::get_if<float>(&*value)) sampled = *typed;
	context.Emit(Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(
		"Test.ParameterCurve.Output"), Vans::VansInvalidTimelineRegistrySlot,
		ParameterCurveOutput{ context.target.object, *base * sampled }, context.section->id);
}

void CollectParameterCurveDependencies(
	const Vans::VansTimelineTrack& track,
	std::vector<Vans::VansTimelineDependency>& dependencies)
{
	dependencies.push_back({ Vans::VansTimelineDependencyKind::ServiceCapability,
		"Test.TypedSink", {}, {}, track.id });
}

class ParameterCurveApplier final : public Vans::IVansTimelineOutputApplier
{
public:
	Vans::VansTimelineOutputTypeId OutputType() const override
	{ return Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>("Test.ParameterCurve.Output"); }
	std::string_view StableName() const override { return "Test.ParameterCurveApplier"; }
	std::uint32_t PayloadSize() const override { return sizeof(ParameterCurveOutput); }
	std::uint32_t PayloadAlignment() const override { return alignof(ParameterCurveOutput); }
	Vans::VansTimelineApplyResult Apply(const Vans::VansTimelineApplyContext&,
		const Vans::VansResolvedTimelineTarget& target,
		Vans::VansTimelineOutputPayloadView payload) override
	{
		const auto* typed = payload.As<ParameterCurveOutput>();
		if (!typed || typed->target != target.object)
			return { Vans::VansTimelineApplyStatus::Failed, {}, "typed target was not preserved" };
		targetHandle = typed->target;
		value = typed->value;
		return { Vans::VansTimelineApplyStatus::Applied };
	}
	bool Restore(Vans::VansTimelineRestoreToken) override { return true; }
	void ReleaseWriter(Vans::VansTimelineWriterHandle) override {}
	void ReleaseAll() override {}
	Vans::VansGenerationHandle targetHandle;
	float value = 0.0f;
};

class RegistryProbeApplier final : public Vans::IVansTimelineOutputApplier
{
public:
	RegistryProbeApplier(Vans::VansTimelineOutputTypeId type, std::uint32_t size,
		std::uint32_t alignment, std::string name)
		: m_Type(type), m_Size(size), m_Alignment(alignment), m_Name(std::move(name)) {}
	Vans::VansTimelineOutputTypeId OutputType() const override { return m_Type; }
	std::string_view StableName() const override { return m_Name; }
	std::uint32_t PayloadSize() const override { return m_Size; }
	std::uint32_t PayloadAlignment() const override { return m_Alignment; }
	Vans::VansTimelineApplyResult Apply(const Vans::VansTimelineApplyContext&,
		const Vans::VansResolvedTimelineTarget&,
		Vans::VansTimelineOutputPayloadView) override
	{ return { Vans::VansTimelineApplyStatus::Applied }; }
	bool Restore(Vans::VansTimelineRestoreToken) override { return true; }
	void ReleaseWriter(Vans::VansTimelineWriterHandle) override {}
	void ReleaseAll() override {}

private:
	Vans::VansTimelineOutputTypeId m_Type;
	std::uint32_t m_Size = 0;
	std::uint32_t m_Alignment = 0;
	std::string m_Name;
};

class ProbeTransformTimelineAccess final : public Vans::IVansTimelineTransformAccess
{
public:
	std::uint32_t ParentTransform(std::uint32_t) const override { return UINT32_MAX; }
	bool CanWrite(const Vans::VansResolvedTimelineTarget&,
		std::string_view physicsPolicy, std::string& error) const override
	{
		++canWriteCount;
		lastPhysicsPolicy = physicsPolicy;
		if (allowWrite) return true;
		error = "Transform Timeline cannot drive a dynamic rigid body";
		return false;
	}
	void NotifyWritten(std::uint32_t transform) override
	{
		++notifyCount;
		lastTransform = transform;
	}

	bool allowWrite = false;
	mutable int canWriteCount = 0;
	mutable std::string lastPhysicsPolicy;
	int notifyCount = 0;
	std::uint32_t lastTransform = UINT32_MAX;
};

struct EventDispatchMutationProbe
{
	int depth = 0;
};

struct EventDisconnectProbe
{
};
}

bool TestEventDispatchMutationContract()
{
	Vans::VansEventBus& bus = Vans::VansEventBus::Get();
	std::vector<int> trace;
	Vans::VansEventConnection deferred;
	auto high = bus.Subscribe<EventDispatchMutationProbe>(
		[&](const EventDispatchMutationProbe& event)
		{
			trace.push_back(event.depth * 10 + 1);
			if (event.depth != 0)
				return;
			deferred = bus.Subscribe<EventDispatchMutationProbe>(
				[&](const EventDispatchMutationProbe& nested)
				{
					trace.push_back(nested.depth * 10 + 4);
				}, Vans::VansEventLane::GameLogic, 40);
			bus.PublishNow(EventDispatchMutationProbe{ 1 });
		}, Vans::VansEventLane::GameLogic, 30);
	auto middle = bus.Subscribe<EventDispatchMutationProbe>(
		[&](const EventDispatchMutationProbe& event)
		{
			trace.push_back(event.depth * 10 + 2);
		}, Vans::VansEventLane::GameLogic, 20);
	auto low = bus.Subscribe<EventDispatchMutationProbe>(
		[&](const EventDispatchMutationProbe& event)
		{
			trace.push_back(event.depth * 10 + 3);
		}, Vans::VansEventLane::GameLogic, 10);

	bus.PublishNow(EventDispatchMutationProbe{ 0 });
	bus.PublishNow(EventDispatchMutationProbe{ 2 });
	const std::vector<int> expected{
		1, 11, 12, 13, 2, 3,
		24, 21, 22, 23
	};
	if (!ExpectTimeline(trace == expected,
		"EventBus nested dispatch did not preserve the stable subscription set and priority order"))
		return false;

	int disconnectedCalls = 0;
	Vans::VansEventConnection victim = bus.Subscribe<EventDisconnectProbe>(
		[&](const EventDisconnectProbe&) { ++disconnectedCalls; },
		Vans::VansEventLane::GameLogic, 10);
	auto disconnecting = bus.Subscribe<EventDisconnectProbe>(
		[&](const EventDisconnectProbe&) { victim.Disconnect(); },
		Vans::VansEventLane::GameLogic, 20);
	bus.PublishNow(EventDisconnectProbe{});
	return ExpectTimeline(disconnectedCalls == 0,
		"EventBus no longer applies callback disconnection to the active dispatch");
}

bool TestTimelineRegistryContract()
{
	const Vans::VansEngineTimelineCatalog engineCatalog = TimelineCatalog();
	if (!ExpectTimeline(static_cast<bool>(engineCatalog),
		"engine Timeline capability catalog failed to build")) return false;
	Vans::VansTimelineTrackExtensionRegistry registry;
	Vans::VansTimelineTrackExtensionDescriptor descriptor;
	descriptor.stableName = "Test.Continuous";
	descriptor.typeId = Vans::VansMakeStableId<Vans::VansTimelineTrackTypeTag>(descriptor.stableName);
	descriptor.compile = Vans::VansCompileTimelineExtensionSchema;
	descriptor.evaluate = [](Vans::VansTimelineExtensionEvaluationContext&) {};
	descriptor.outputs.push_back({ Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>("Test.Output"),
		"Test.Output", sizeof(std::uint32_t), alignof(std::uint32_t), true });
	std::string error;
	if (!ExpectTimeline(registry.Register(descriptor, error), error.c_str())) return false;
	if (!ExpectTimeline(!registry.Register(descriptor, error), "duplicate extension was accepted")) return false;
	if (!ExpectTimeline(registry.Seal(error), error.c_str())) return false;
	if (!ExpectTimeline(!registry.Register(std::move(descriptor), error), "sealed registry accepted registration")) return false;
	Vans::VansTimelineAsset previewAsset;
	previewAsset.durationTicks = 1;
	previewAsset.playbackRange = { 0, 1 };
	previewAsset.workRange = previewAsset.playbackRange;
	Vans::VansTimelineTrack previewTrack;
	previewTrack.id = "preview-track";
	previewTrack.type = Vans::VansTimelineTrackTypeRef::FromName("Test.Continuous");
	previewAsset.tracks.push_back(std::move(previewTrack));
	Vans::VansTimelineCompileOptions previewOptions;
	previewOptions.extensions = &registry;
	previewOptions.validation.preview = true;
	previewOptions.validation.requireRuntimeCapabilities = true;
	previewOptions.validation.hasOutputApplier = [](Vans::VansTimelineOutputTypeId)
	{ return false; };
	const auto invalidPreview = Vans::VansTimelineCompiler::Compile(previewAsset, previewOptions);
	const bool previewRejectedMissingApplier = std::any_of(
		invalidPreview.diagnostics.begin(), invalidPreview.diagnostics.end(), [](const auto& diagnostic)
		{ return diagnostic.code == "Timeline.ApplierMissing"; });
	if (!ExpectTimeline(!invalidPreview && previewRejectedMissingApplier,
		"Timeline preview accepted a track without its required runtime applier")) return false;
	const auto& builtIns = *engineCatalog.trackExtensions;
	const std::unordered_set<std::string_view> expected{
		Vans::TimelineNames::Transform, Vans::TimelineNames::Property,
		Vans::TimelineNames::Activation, Vans::TimelineNames::Constraint,
		Vans::TimelineNames::AnimationClip, Vans::TimelineNames::AnimatorParameter,
		Vans::TimelineNames::BoneOverride, Vans::TimelineNames::Audio,
		Vans::TimelineNames::Media, Vans::TimelineNames::Particle,
		Vans::TimelineNames::CameraCut, Vans::TimelineNames::CameraProperty,
		Vans::TimelineNames::CameraShake, Vans::TimelineNames::FadePostProcess,
		Vans::TimelineNames::Light, Vans::TimelineNames::MaterialParameter,
		Vans::TimelineNames::MaterialSwitch, Vans::TimelineNames::UIState,
		Vans::TimelineNames::EventSignal, Vans::TimelineNames::SubTimeline,
		Vans::TimelineNames::TimeScale };
	if (!ExpectTimeline(builtIns.All().size() >= expected.size() && builtIns.ManifestHash() != 0,
		"built-in registry size or manifest is wrong")) return false;
	for (std::string_view name : expected)
		if (!ExpectTimeline(builtIns.Resolve(name) != nullptr,
			"built-in registry is missing a declared capability")) return false;
	const auto* activation = builtIns.Resolve(Vans::TimelineNames::Activation);
	if (!ExpectTimeline(activation && activation->sourceSchema.fields.size() == 4 &&
		std::none_of(activation->sourceSchema.fields.begin(), activation->sourceSchema.fields.end(),
			[](const Vans::VansTimelineSourceField& field) { return field.name == "useCommandBuffer"; }),
		"Activation schema still exposes the non-functional command-buffer switch")) return false;
	if (!ExpectTimeline(!builtIns.Resolve("Timeline.Spawnable") &&
		!builtIns.Resolve("Timeline.SceneState"),
		"removed no-op Timeline capabilities are still registered")) return false;
	if (!ExpectTimeline(
		engineCatalog.clocks->Resolve(Vans::VansMakeStableId<Vans::VansTimelineClockTag>(
			Vans::TimelineClockNames::GameTime)) != nullptr &&
		engineCatalog.clocks->Resolve(Vans::VansMakeStableId<Vans::VansTimelineClockTag>(
			Vans::TimelineClockNames::Manual)) != nullptr &&
		engineCatalog.clocks->Resolve(Vans::VansMakeStableId<Vans::VansTimelineClockTag>(
			"Timeline.Clock.UnscaledTime")) == nullptr &&
		engineCatalog.clocks->Resolve(Vans::VansMakeStableId<Vans::VansTimelineClockTag>(
			"Timeline.Clock.FixedTick")) == nullptr,
		"engine Timeline catalog exposes unimplemented clock modes")) return false;
	const auto outputType = Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>("Test.Output");
	Vans::VansTimelineApplierRegistry missingApplier;
	if (!ExpectTimeline(!Vans::VansValidateEngineTimelineRegistries(
		registry, missingApplier, error) && error.rfind("Timeline.ApplierMissing", 0) == 0,
		"Timeline registry pair accepted a required output without an applier")) return false;

	Vans::VansTimelineApplierRegistry matchingApplier;
	if (!matchingApplier.Register(std::make_shared<RegistryProbeApplier>(
		outputType, static_cast<std::uint32_t>(sizeof(std::uint32_t)),
		static_cast<std::uint32_t>(alignof(std::uint32_t)), "Test.OutputApplier"), error))
		return false;
	if (!ExpectTimeline(Vans::VansValidateEngineTimelineRegistries(
		registry, matchingApplier, error), error.c_str())) return false;

	Vans::VansTimelineApplierRegistry extraApplier;
	const auto extraType = Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>("Test.ExtraOutput");
	if (!extraApplier.Register(std::make_shared<RegistryProbeApplier>(
		outputType, static_cast<std::uint32_t>(sizeof(std::uint32_t)),
		static_cast<std::uint32_t>(alignof(std::uint32_t)), "Test.OutputApplier"), error) ||
		!extraApplier.Register(std::make_shared<RegistryProbeApplier>(
		extraType, static_cast<std::uint32_t>(sizeof(std::uint32_t)),
		static_cast<std::uint32_t>(alignof(std::uint32_t)), "Test.ExtraApplier"), error))
		return false;
	if (!ExpectTimeline(!Vans::VansValidateEngineTimelineRegistries(
		registry, extraApplier, error) && error.rfind("Timeline.TrackOutputMissing", 0) == 0,
		"Timeline registry pair did not reject an unmatched registration set")) return false;

	Vans::VansTimelineApplierRegistry emptyAppliers;
	if (!ExpectTimeline(!emptyAppliers.Seal(false, error) &&
		error == "Timeline.ApplierRegistryEmpty",
		"engine applier registry accepted an implicit empty table")) return false;
	if (!ExpectTimeline(emptyAppliers.Seal(true, error) && emptyAppliers.ManifestHash() != 0,
		"explicit event-only applier registry could not be sealed")) return false;
	auto emptyRuntimeAppliers = std::make_shared<Vans::VansTimelineApplierRegistry>();
	if (!emptyRuntimeAppliers->Seal(true, error)) return false;
	Vans::VansTimelineRuntimeSystem runtime(*engineCatalog.clocks);
	if (!ExpectTimeline(!runtime.SetApplierRegistry(emptyRuntimeAppliers, 1, error) &&
		error == "Timeline.ApplierRegistryEmpty",
		"engine runtime accepted an explicitly empty applier registry")) return false;
	Vans::VansTimelinePropertyAccessRegistry emptyProperties;
	if (!ExpectTimeline(!emptyProperties.Seal(false, error) &&
		error == "Timeline.PropertyAccessRegistryEmpty",
		"property access registry accepted an implicit empty table")) return false;
	Vans::VansTimelinePayloadSchemaRegistry emptyPayloads;
	if (!ExpectTimeline(!emptyPayloads.Seal(false, error) && error == "Event.PayloadRegistryEmpty" &&
		emptyPayloads.Seal(true, error) && emptyPayloads.IsSealed(),
		"payload registry did not preserve its explicit empty-project policy")) return false;
	const Vans::VansTimelinePropertyAccessRegistry& propertyAccess =
		*engineCatalog.propertyAccess;
	if (!ExpectTimeline(propertyAccess.IsSealed() && !propertyAccess.Empty() &&
		propertyAccess.ManifestHash() != 0 && propertyAccess.Descriptors().size() == 15,
		"engine property access registry is unavailable")) return false;
	for (std::string_view name : { "Transform.Position", "Transform.Rotation", "Transform.Scale" })
	{
		const auto* property = propertyAccess.Resolve(name);
		if (!ExpectTimeline(property &&
			property->writeDomain == Vans::VansTimelinePropertyWriteDomain::Transform,
			"Transform property accessor is missing its Transform write domain")) return false;
	}
	Vans::VansTimelinePropertyAccessRegistry transformDomain;
	Vans::VansTimelinePropertyAccessRegistry propertyDomain;
	auto transformDescriptor = *propertyAccess.Resolve("Transform.Position");
	auto propertyDescriptor = transformDescriptor;
	propertyDescriptor.writeDomain = Vans::VansTimelinePropertyWriteDomain::Property;
	if (!transformDomain.Register(std::move(transformDescriptor), error) ||
		!propertyDomain.Register(std::move(propertyDescriptor), error) ||
		!transformDomain.Seal(false, error) || !propertyDomain.Seal(false, error) ||
		!ExpectTimeline(transformDomain.ManifestHash() != propertyDomain.ManifestHash(),
			"property write-domain changes did not invalidate the registry manifest")) return false;
	Vans::VansRuntimeWorld audioWorld;
	VansEngine::VansAudioManager audioManager;
	Vans::VansTimelineApplierRegistry audioAppliers;
	if (!Vans::VansRegisterAudioTimelineIntegration(
		audioWorld, audioManager, audioAppliers, error)) return false;
	const auto audioType = Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(
		std::string(Vans::TimelineNames::Audio) + ".Output");
	Vans::IVansTimelineOutputApplier* audioApplier = audioAppliers.At(audioAppliers.SlotOf(audioType));
	if (!ExpectTimeline(audioApplier && audioApplier->Restore({}),
		"stateless Audio Timeline restore reports a false failure")) return false;
	return true;
}

bool TestTimelinePropertyTransformContract()
{
	Vans::VansTimelineAsset asset = MakeProbeAsset(Vans::TimelineNames::Property);
	auto& track = asset.tracks.front();
	track.extensionData = Vans::VansSerializedValue::Object({
		{ "descriptorId", Vans::VansSerializedValue::String("Transform.Position") },
		{ "componentType", Vans::VansSerializedValue::String("transform") },
		{ "valueType", Vans::VansSerializedValue::String("Vec3") } });
	track.sections.front().channels.front().name = "value";

	Vans::VansTimelineCompileOptions options;
	options.extensions = TimelineCatalog().trackExtensions;
	const auto compiled = Vans::VansTimelineCompiler::Compile(asset, options);
	if (!ExpectTimeline(static_cast<bool>(compiled), compiled.diagnostics.empty()
		? "Transform property Timeline failed compilation" : compiled.diagnostics.front().message.c_str()))
		return false;

	Vans::VansRuntimeWorld world;
	const Vans::VansEntityHandle entity = world.CreateEntity({ "probe-entity", "Property Transform" });
	const std::uint32_t transformId = Vans::VansTransformStore::Allocate();
	struct TransformLease
	{
		std::uint32_t id;
		~TransformLease() { Vans::VansTransformStore::Release(id); }
	} transformLease{ transformId };
	world.AddComponent(entity, Vans::VansRuntimeComponentType_Transform,
		Vans::VansRuntimeTransformComponent{ transformId });
	Vans::VansTransform transform = Vans::VansTransformStore::Read(transformId);
	transform.m_Position = { 4.0f, 5.0f, 6.0f };
	Vans::VansTransformStore::Write(transformId, transform);

	std::string error;
	const Vans::VansTimelinePropertyAccessRegistry& properties =
		*TimelineCatalog().propertyAccess;
	auto access = std::make_shared<ProbeTransformTimelineAccess>();
	Vans::VansTimelineApplierRegistry appliers;
	if (!Vans::VansRegisterPropertyTimelineIntegration(
		world, properties, access, appliers, error) || !appliers.Seal(false, error)) return false;
	const auto outputType = Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(
		std::string(Vans::TimelineNames::Property) + ".Output");
	Vans::IVansTimelineOutputApplier* applier = appliers.At(appliers.SlotOf(outputType));
	const auto& tracks = compiled.timeline->Tracks(Vans::VansTimelineEvaluationPhase::PostScript);
	if (!applier || tracks.empty() || tracks.front().sections.empty()) return false;
	const auto& compiledTrack = tracks.front();
	const auto& compiledSection = compiledTrack.sections.front();
	Vans::VansTimelineApplyContext context{
		*compiled.timeline, compiledTrack, &compiledSection, { 0, 1 }, { 0, 1 },
		false, { 0, 1 }, {},
		Vans::VansTimelineBlendMode::Override, Vans::VansTimelineCompletionMode::RestoreState };
	Vans::VansResolvedTimelineTarget target;
	target.entity = entity;
	target.rootOwner = entity;
	target.valid = true;
	Vans::VansTimelineSampleOutput sample;
	sample.localTick = 1;
	sample.weight = 1.0;
	sample.active = true;
	const Vans::VansTimelineOutputPayloadView payload{
		reinterpret_cast<const std::byte*>(&sample), sizeof(sample), alignof(decltype(sample)) };

	const auto rejected = applier->Apply(context, target, payload);
	if (!ExpectTimeline(rejected.status == Vans::VansTimelineApplyStatus::Failed &&
		access->canWriteCount == 1 && access->lastPhysicsPolicy == "RejectDynamicBody" &&
		access->notifyCount == 0 && Vans::VansTransformStore::Read(transformId).m_Position == glm::vec3(4.0f, 5.0f, 6.0f) &&
		!rejected.restore.handle.IsValid(),
		"Transform property bypassed its write gate or mutated state after rejection")) return false;

	access->allowWrite = true;
	const auto accepted = applier->Apply(context, target, payload);
	const Vans::VansTimelineResourceId expectedResource = Vans::VansMakeTimelineTransformResource(entity);
	if (!ExpectTimeline(accepted.status == Vans::VansTimelineApplyStatus::Applied &&
		accepted.restore.handle.IsValid() && accepted.restore.resource == expectedResource &&
		Vans::VansTransformStore::Read(transformId).m_Position == glm::vec3(1.0f, 2.0f, 3.0f) &&
		access->notifyCount == 1 && access->lastTransform == transformId &&
		expectedResource.type == Vans::VansStableHash64("Scene.Transform"),
		"Transform property did not use the shared write notification and resource contract")) return false;
	target.entity = {};
	if (!ExpectTimeline(applier->Restore(accepted.restore) &&
		Vans::VansTransformStore::Read(transformId).m_Position == glm::vec3(4.0f, 5.0f, 6.0f) &&
		access->notifyCount == 2,
		"Transform property restore did not restore state through the shared write contract")) return false;
	return true;
}

bool TestTimelineSerializationContract()
{
	using Json = nlohmann::ordered_json;
	const Json current = {
		{ "assetKind", "Timeline" }, { "durationTicks", 1000 },
		{ "playbackRange", { { "startTick", 0 }, { "endTick", 1000 } } },
		{ "workRange", { { "startTick", 0 }, { "endTick", 1000 } } },
		{ "parameters", Json::array() },
		{ "bindings", Json::array({ {
			{ "id", "component-binding" }, { "kind", "SceneComponent" },
			{ "componentGuid", "component-guid" }, { "componentType", "transform" }
		} }) }, { "groups", Json::array() }, { "markers", Json::array() },
		{ "tracks", Json::array({ {
			{ "id", "track" }, { "type", "Timeline.FadePostProcess" },
			{ "condition", { { "parameterId", 0 }, { "expectedValue", nullptr }, { "negate", false } } },
			{ "extensionData", { { "mode", "Fade" } } }, { "sections", Json::array() }
		} }) }
	};
	Vans::VansTimelineAsset decoded;
	std::string error;
	if (!ExpectTimeline(Vans::VansTimelineSerialization::Decode(current, decoded, error), error.c_str())) return false;
	const Json encoded = Vans::VansTimelineSerialization::Encode(decoded);
	if (!ExpectTimeline(encoded["tracks"][0].contains("extensionData") &&
		!encoded["tracks"][0].contains("config") &&
		encoded["bindings"][0]["componentType"] == "transform" &&
		!encoded["bindings"][0].contains("componentTypeId"),
		"canonical Timeline did not preserve extension data or stable component type names")) return false;
	Vans::VansTimelineAsset roundTrip;
	if (!ExpectTimeline(Vans::VansTimelineSerialization::Decode(encoded, roundTrip, error), error.c_str())) return false;
	if (!ExpectTimeline(Vans::VansTimelineSerialization::Encode(roundTrip) == encoded,
		"canonical Timeline roundtrip is unstable")) return false;
	Json obsoleteIntegerType = current;
	obsoleteIntegerType["bindings"][0].erase("componentType");
	obsoleteIntegerType["bindings"][0]["componentTypeId"] = Vans::VansRuntimeComponentType_Transform;
	if (!ExpectTimeline(!Vans::VansTimelineSerialization::Decode(obsoleteIntegerType, roundTrip, error),
		"Timeline accepted obsolete integer componentTypeId disk ABI")) return false;
	return true;
}

namespace
{
bool TestTimelineExtensionFieldEditing(Vans::VansTimelineEditService& edit)
{
	using Type = Vans::VansTimelineValueType;
	using Value = Vans::VansSerializedValue;
	struct Case
	{
		std::string_view trackType;
		const char* identity;
		const char* typeField;
		const char* inheritedType;
		const char* overrideType;
		const char* newType;
		Type expectedInherited;
		Type expectedOverride;
		Type expectedNew;
		Vans::VansTimelineValue key;
	};
	const Case cases[] = {
		{ Vans::TimelineNames::AnimatorParameter, "parameterName", "parameterType", "Trigger", "Int", "Vector3",
			Type::Bool, Type::Int32, Type::Vec3, Vans::VansTimelineVec3{{ 1, 2, 3 }} },
		{ Vans::TimelineNames::MaterialParameter, "parameterName", "parameterType", "ColorLinear", "Vec2", "Float",
			Type::ColorLinear, Type::Vec2, Type::Float, 1.5f },
		{ Vans::TimelineNames::UIState, "screen", "valueType", "String", "Int64", "Bool",
			Type::String, Type::Int64, Type::Bool, true },
		{ "Action.Parameter", "variable", "valueType", "Vec3", "Double", "Int32",
			Type::Vec3, Type::Double, Type::Int32, std::int32_t{42} }
	};
	for (const auto& fixture : cases)
	{
		const auto type = Vans::VansMakeStableId<Vans::VansTimelineTrackTypeTag>(fixture.trackType);
		const auto initialFields = Value::Object({
			{ fixture.identity, Value::String("Track identity") },
			{ fixture.typeField, Value::String(fixture.inheritedType) }
		});
		auto trackFields = initialFields;
		if (fixture.trackType == Vans::TimelineNames::MaterialParameter)
			Vans::SetSerializedObjectField(trackFields, "materialSlotId", Value::String("slot"));
		if (fixture.trackType == "Action.Parameter")
			Vans::SetSerializedObjectField(trackFields, "actionScope", Value::String("HostQuery"));
		const auto track = edit.AddTrack(type, fixture.trackType == Vans::TimelineNames::UIState ? "" : "probe-binding",
			{}, trackFields);
		if (!ExpectTimeline(track.success, "Could not stage the registered dynamic Timeline track")) return false;

		Vans::VansTimelineSection inherited;
		inherited.extensionData = Value::Object({ { fixture.identity, Value::String("Section identity") } });
		const auto first = edit.AddSection(track.objectId, inherited);
		Vans::VansTimelineSection overridden;
		overridden.startTick = 1;
		const auto second = edit.AddSection(track.objectId, overridden);
		const auto& sections = [&]() -> const std::vector<Vans::VansTimelineSection>&
		{
			return edit.Asset().tracks.back().sections;
		};
		if (!ExpectTimeline(first && second && sections().size() == 2 &&
			sections()[0].channels.front().type == fixture.expectedInherited,
			"Adding a partial override lost the inherited Timeline channel type")) return false;

		const auto override = Value::Object({ { fixture.typeField, Value::String(fixture.overrideType) } });
		auto updated = trackFields;
		Vans::SetSerializedObjectField(updated, fixture.typeField, Value::String(fixture.newType));
		const auto firstChannelId = sections()[0].channels.front().id;
		const auto secondChannelId = sections()[1].channels.front().id;
		if (!ExpectTimeline(edit.SetExtensionData(track.objectId, second.objectId, override) &&
			edit.SetExtensionData(track.objectId, {}, updated) &&
			sections()[0].channels.front().id == firstChannelId &&
			sections()[0].channels.front().type == fixture.expectedNew &&
			sections()[1].channels.front().id == secondChannelId &&
			sections()[1].channels.front().type == fixture.expectedOverride &&
			edit.Undo() && sections()[0].channels.front().type == fixture.expectedInherited &&
			sections()[1].channels.front().type == fixture.expectedOverride &&
			edit.Redo() && sections()[0].channels.front().type == fixture.expectedNew,
			"Timeline field edits did not preserve independent section types or undo atomically")) return false;

		if (!ExpectTimeline(edit.SetExtensionData(track.objectId, second.objectId, Value::Object({})) &&
			!sections()[1].extensionData && sections()[1].channels.front().type == fixture.expectedNew &&
			edit.AddKey(track.objectId, first.objectId, 0, { {}, 0, fixture.key }),
			"Restoring the track value did not restore the inherited channel type")) return false;
		const auto revision = edit.Document()->sourceDocument.CurrentStateId();
		if (!ExpectTimeline(!edit.SetExtensionData(track.objectId, {}, trackFields) &&
			!edit.SetExtensionData(track.objectId, first.objectId, override) &&
			edit.Document()->sourceDocument.CurrentStateId() == revision &&
			Vans::VansTimelineValuesEqual(sections()[0].channels.front().keys.front().value, fixture.key) &&
			sections()[1].channels.front().type == fixture.expectedNew,
			"Rejected type edits changed compatible channels, keys, or history")) return false;

		auto locked = edit.Asset();
		locked.tracks.back().sections[1].locked = true;
		if (!ExpectTimeline(edit.ReplaceAsset(std::move(locked)) &&
			!edit.SetExtensionData(track.objectId, second.objectId, override),
			"Timeline section field edit bypassed the section lock")) return false;
	}
	Vans::VansTimelineCompileOptions options;
	options.extensions = TimelineCatalog().trackExtensions;
	if (!ExpectTimeline(static_cast<bool>(Vans::VansTimelineCompiler::Compile(edit.Asset(), options)),
		"Edited schema-driven Timeline tracks failed to compile")) return false;
	std::cout << "TIMELINE_DYNAMIC_CHANNEL_PASS tracks=4 inherited=type+override retag=atomic history=undo+redo keyed=protected\n";
	return true;
}
}

bool TestTimelineCatalogAuthoring(Vans::VansTimelineEditService& edit, std::vector<Vans::VansTimelineAsset>* fixtures)
{
	using namespace Vans;
	using Json=nlohmann::ordered_json;
	const auto saved=edit.Asset();
	const auto& extensions=edit.TrackExtensions();
	const auto descriptors=VansTimelineTrackDescriptorRegistry::Build(extensions);
	Json report=Json::array(); bool passed=true; std::size_t fields=0,channels=0;
	for(const auto& extension:extensions.All())
	{
		Json row={{"type",extension.stableName},{"category",extension.category},
			{"flags",static_cast<std::uint32_t>(extension.flags)},{"binding",static_cast<int>(extension.binding)},
			{"asset_kind",extension.sectionAssetKind},
			{"fields",Json::array()},{"channels",Json::array()},{"outputs",Json::array()}};
		for(const auto& field:extension.sourceSchema.fields) {
			row["fields"].push_back({{"name",field.name},{"type",VansTimelineSerialization::ValueTypeName(field.type)},
				{"required",field.required},{"enum",field.enumValues},
				{"default",EncodeSerializedValueJson<Json>(VansTimelineEncodeSourceValue(field.defaultValue))}}); ++fields;
		}
		for(const auto& channel:extension.sourceSchema.channels) {
			row["channels"].push_back({{"name",channel.name},{"type",VansTimelineSerialization::ValueTypeName(channel.type)},
				{"required",channel.required},{"type_field",channel.typeField}}); ++channels;
		}
		for(const auto& output:extension.outputs) row["outputs"].push_back({{"name",output.stableName},{"applier_required",output.applierRequired}});
		const auto run=[&]() -> bool {
			const auto check=[&](bool condition,const char* stage,const std::string& error={}) {
				if(!condition) {row["failed_stage"]=stage;row["error"]=error;}
				return condition;
			};
			const auto op=[&](TimelineEditResult result,const char* stage) {return check(result.success,stage,result.message);};
			const auto* descriptor=VansTimelineTrackDescriptorRegistry::Find(descriptors,extension.typeId);
			if(!check(descriptor && descriptor->stableName==extension.stableName && descriptor->schema==&extension.sourceSchema,
				"descriptor_identity")) return false;
			if(!check(extension.sectionAssetKind.empty() || descriptor->sectionAssetType!=EditorAPI::AssetType::Unknown,
				"declared_asset_picker")) return false;
			if(extension.stableName==TimelineNames::MaterialSwitch &&
				!check(extension.sectionAssetKind=="Material" && descriptor->sectionAssetType==EditorAPI::AssetType::Material,
					"material_switch_picker")) return false;
			auto base=MakeProbeAsset(); base.tracks.clear();
			if(!op(edit.ReplaceAsset(base),"reset_owned_document")) return false;
			const auto binding=extension.binding==VansTimelineBindingRequirement::None ? "" : "probe-binding";
			const auto added=extension.stableName==TimelineNames::Property ?
				edit.AddPropertyTrack("probe-binding","Transform.Position") : edit.AddTrack(extension.typeId,binding);
			if(!op(added,"add_track_from_catalog")) return false;
			auto data=edit.Asset().tracks.front().extensionData; bool configured=false;
			for(const auto& field:extension.sourceSchema.fields)
				if(field.required && field.type==VansTimelineValueType::String) {
					const auto* value=VansTimelineFindSourceField(data,field.name);
					if(value && value->kind==VansSerializedValue::Kind::String && value->stringValue.empty()) {
						SetSerializedObjectField(data,field.name,VansSerializedValue::String("Catalog_"+field.name)); configured=true;
					}
				}
			if(configured && !op(edit.SetExtensionData(added.objectId,{},std::move(data)),"configure_required_identity")) return false;
			row["configured_required_strings"]=configured;
			if(descriptor->supportsSections) {
				VansTimelineSection section; section.startTick=100; section.durationTicks=descriptor->pointOnly ? 1 : 100;
				const auto created=edit.AddSection(added.objectId,section);
				if(!op(created,"add_typed_section")) return false;
				const auto original=edit.Asset().tracks.front().sections.front();
				row["created_channels"]=Json::array();
				for(const auto& channel:original.channels) row["created_channels"].push_back({{"name",channel.name},
					{"type",VansTimelineSerialization::ValueTypeName(channel.type)}});
				if(!op(edit.RenameObject(created.objectId,u8"联合验收片段"),"rename_section")) return false;
				const auto copied=edit.DuplicateSection(added.objectId,created.objectId,200);
				if(!op(copied,"duplicate_section") || !check(copied.objectId!=created.objectId,"new_section_identity") ||
					!op(edit.Undo(),"undo_duplicate") || !op(edit.Redo(),"redo_duplicate")) return false;
				if(!check(edit.Asset().tracks.front().sections.size()==2,"duplicate_topology")) return false;
				if(!op(edit.Undo(),"remove_duplicate_with_undo") || !op(edit.RemoveObject(created.objectId),"remove_section") ||
					!op(edit.Undo(),"undo_remove_section")) return false;
				if(!op(edit.SetTrackLocked(added.objectId,true),"lock_track")) return false;
				const auto lockState=edit.Document()->sourceDocument.CurrentStateId();
				if(!check(!edit.AddSection(added.objectId,section) && edit.Document()->sourceDocument.CurrentStateId()==lockState,
					"locked_add_atomic")) return false;
				if(!op(edit.Undo(),"undo_track_lock")) return false;
			}
			VansTimelineGroup group; group.name=u8"联合验收分组";
			const auto grouped=edit.AddGroup(group);
			if(!op(grouped,"add_group") || !op(edit.MoveTrack(added.objectId,grouped.objectId),"move_into_group")) return false;
			const auto copy=edit.PasteTrack(edit.Asset().tracks.front());
			if(!op(copy,"paste_track") || !check(copy.objectId!=added.objectId,"new_track_identity") ||
				!op(edit.Undo(),"undo_paste_track")) return false;
			VansTimelineAsset decoded; std::string error;
			if(!check(VansTimelineSerialization::Decode(VansTimelineSerialization::Encode(edit.Asset()),decoded,error),"codec_roundtrip",error)) return false;
			if(!check(decoded.tracks.size()==1 && decoded.tracks.front().type.typeId==extension.typeId &&
				decoded.tracks.front().groupId==grouped.objectId,"codec_identity")) return false;
			row["authored_track"]=VansTimelineSerialization::Encode(decoded)["tracks"][0];
			if(!extension.sectionAssetKind.empty()) {
				auto dependencyFixture=decoded;
				dependencyFixture.tracks.front().sections.front().assetGuid="catalog-section-dependency";
				VansTimelineDiagnostics diagnostics;
				const auto dependencies=VansTimelineDependencyBuilder::CollectDirect(dependencyFixture,extensions,diagnostics);
				if(!check(diagnostics.empty() && std::any_of(dependencies.begin(),dependencies.end(),[&](const auto& dependency) {
					return dependency.guid=="catalog-section-dependency" && dependency.stableType==extension.sectionAssetKind;
				}),"section_asset_dependency")) return false;
				row["asset_picker_and_dependency"]=true;
			}
			if(fixtures) fixtures->push_back(decoded);
			row["status"]="AUTHORING_STRUCTURE_PASS_RUNTIME_BUSINESS_SEPARATE";
			return true;
		};
		if(!run()) {row["status"]="FAILED";passed=false;}
		report.push_back(std::move(row));
	}
	const auto restored=edit.ReplaceAsset(saved);
	std::cout<<"TIMELINE_CATALOG_AUTHORING "<<report.dump()<<"\n";
	std::cout<<"TIMELINE_CATALOG_AUTHORING_SUMMARY tracks="<<report.size()<<" fields="<<fields<<" channels="<<channels
		<<" result="<<(passed && restored ? "PASS" : "FAIL")<<" scope=authoring_structure_not_runtime_business\n";
	return passed && restored;
}

static bool TestTimelineSourcePhaseEditing(Vans::VansTimelineEditService& edit)
{
	using namespace Vans;
	const auto saved = edit.Asset();
	for (bool lockTrack : {false,true})
	{
		auto locked = MakeProbeAsset();
		locked.tracks.front().locked = lockTrack;
		locked.tracks.front().sections.front().locked = !lockTrack;
		if (!ExpectTimeline(edit.ReplaceAsset(locked).success,"Locked Timeline fixture could not load")) return false;
		const auto state=edit.Document()->sourceDocument.CurrentStateId();
		const auto root=VansTimelineSerialization::Encode(edit.Asset());
		const std::unordered_set<VansTimelineId> keys{"probe-key"}, sections{"probe-section"};
		if (!ExpectTimeline(!edit.AddKey("probe-track","probe-section",0,{{},10,VansTimelineVec3{{1,2,3}}}) &&
			!edit.MoveKey("probe-track","probe-section",0,"probe-key",100) &&
			!edit.SetKeyValue("probe-track","probe-section",0,"probe-key",VansTimelineVec3{{3,2,1}}) &&
			!edit.ReplaceChannelKeys("probe-track","probe-section",0,{}) &&
			!edit.MoveKeysBy(keys,10) && !edit.DuplicateKeys(keys,10) &&
			!edit.MoveSection("probe-track","probe-section",1) && !edit.MoveSectionsBy(sections,1) &&
			!edit.SplitSection("probe-track","probe-section",400) && !edit.ScaleSection("probe-track","probe-section",800) &&
			!edit.RenameObject("probe-section","Changed") && !edit.RemoveObject("probe-key") &&
			!edit.RemoveObject("probe-channel") && !edit.RemoveObject("probe-section") &&
			edit.Document()->sourceDocument.CurrentStateId()==state && VansTimelineSerialization::Encode(edit.Asset())==root,
			"Timeline lock was bypassed by a direct key/section command or changed history")) return false;
		if(lockTrack && !ExpectTimeline(!edit.AddSection("probe-track",{}) && !edit.MoveTrack("probe-track",{},{}),
			"Locked Timeline track accepted a structural command")) return false;
	}
	auto mixed=MakeProbeAsset(); auto second=mixed.tracks.front().sections.front();
	second.id="locked-section"; second.channels.front().id="locked-channel";
	second.channels.front().keys.front().id="locked-key"; second.locked=true;
	mixed.tracks.front().sections.push_back(second);
	if(!ExpectTimeline(edit.ReplaceAsset(mixed).success,"Mixed lock fixture could not load")) return false;
	const auto mixedState=edit.Document()->sourceDocument.CurrentStateId();
	const auto mixedRoot=VansTimelineSerialization::Encode(edit.Asset());
	if(!ExpectTimeline(!edit.MoveKeysBy({"probe-key","locked-key"},10) &&
		!edit.DuplicateKeys({"probe-key","locked-key"},10) &&
		!edit.MoveSectionsBy({"probe-section","locked-section"},10) &&
		edit.Document()->sourceDocument.CurrentStateId()==mixedState && VansTimelineSerialization::Encode(edit.Asset())==mixedRoot,
		"Mixed locked selection partially changed unlocked Timeline objects")) return false;
	for (double invalid : {-1.0,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN(),
		static_cast<double>(std::numeric_limits<VansTimelineTick>::max())})
	{
		auto bad=MakeProbeAsset(); bad.tracks.front().sections.front().sourceOffsetTicks=invalid;
		if(!ExpectTimeline(!edit.ReplaceAsset(bad) && edit.Document()->sourceDocument.CurrentStateId()==mixedState,
			"Invalid source offset was published to authoring history")) return false;
	}
	std::cout<<"TIMELINE_LOCK_COMMAND_PASS scopes=track+section mixed=atomic source_phase_invalid=4 history=unchanged\n";
	std::size_t cases = 0, samples = 0;
	const auto map = [](const auto& section, VansTimelineTick tick)
	{
		return VansTimelineSectionTimeMapper::Map(tick, section.startTick, section.durationTicks,
			section.sourceInTick, section.sourceOutTick, section.playRate, section.reverse,
			section.loopMode, section.loopCount, section.sourceOffsetTicks);
	};
	for (double rate : { .1, .3, .5, 1.0, 1.3, 1.95, 2.7, 5.0 })
	for (bool reverse : { false, true })
	for (auto loop : { VansTimelineLoopMode::None, VansTimelineLoopMode::Loop, VansTimelineLoopMode::PingPong })
	for (double phase : { 0.0, .25, 111.3 })
	for (bool implicitSpan : { false, true })
	{
		auto asset = MakeProbeAsset();
		auto& source = asset.tracks.front().sections.front();
		source.startTick = 17; source.durationTicks = loop == VansTimelineLoopMode::None ? 180 : 223;
		source.sourceInTick = 13; source.sourceOutTick = implicitSpan ? -1 : (loop == VansTimelineLoopMode::None ? 1013 : 126);
		source.sourceOffsetTicks = phase; source.playRate = rate; source.reverse = reverse;
		source.loopMode = loop; source.loopCount = 32; source.ranges.clear();
		source.channels.front().keys.front().interpolation = VansTimelineInterpolation::Linear;
		source.channels.front().keys.push_back({ "phase-tail", 1900, VansTimelineVec3{{9,5,2}}, VansTimelineInterpolation::Linear });
		const auto cut = source.startTick + 23;
		if (!map(source, cut).active) continue;
		if (!ExpectTimeline(edit.ReplaceAsset(asset).success, "Source-phase matrix could not stage its source curve")) return false;
		const auto split = edit.SplitSection("probe-track", "probe-section", cut);
		if (!ExpectTimeline(split.success, split.message.c_str())) return false;
		const auto halves = edit.Asset().tracks.front().sections;
		if (!ExpectTimeline(halves.size() == 2 && halves.front().sourceInTick == source.sourceInTick &&
			halves.back().sourceInTick == source.sourceInTick && halves.back().channels.front().keys.size() == 2,
			"Mapped split changed the source window or truncated interpolation neighbours")) return false;
		for (VansTimelineTick local = 0; local < source.durationTicks; ++local)
		{
			const auto tick = source.startTick + local;
			const auto before = map(source, tick), after = map(local < 23 ? halves.front() : halves.back(), tick);
			if (before.active != after.active || (before.active &&
				(before.localTick != after.localTick || before.loopIndex != after.loopIndex || before.reversed != after.reversed)))
			{
				std::cerr << "TIMELINE_PHASE_MISMATCH rate=" << rate << " reverse=" << reverse << " loop=" << int(loop)
					<< " phase=" << phase << " implicit=" << implicitSpan << " local=" << local
					<< " before=" << before.localTick << " after=" << after.localTick << '\n';
				return false;
			}
			if (before.active)
			{
				const auto a = VansTimelineEvaluator::SampleChannel(source.channels.front(), before.localTick);
				const auto b = VansTimelineEvaluator::SampleChannel(halves.back().channels.front(), after.localTick);
				if (!ExpectTimeline(a && b && VansTimelineValuesEqual(*a, *b), "Mapped split changed its sampled curve value")) return false;
			}
			++samples;
		}
		VansTimelineAsset decoded; std::string error;
		if (!ExpectTimeline(VansTimelineSerialization::Decode(VansTimelineSerialization::Encode(edit.Asset()), decoded, error), error.c_str())) return false;
		VansTimelineCompileOptions options; options.extensions = TimelineCatalog().trackExtensions;
		const auto compiled = VansTimelineCompiler::Compile(decoded, options);
		if (!ExpectTimeline(compiled && compiled.timeline->Tracks(VansTimelineEvaluationPhase::PostScript).front().sections.back().sourceOffsetTicks == halves.back().sourceOffsetTicks,
			"Source phase was lost by serialization or compilation")) return false;
		if (!ExpectTimeline(edit.Undo() && edit.Asset().tracks.front().sections.size() == 1 &&
			edit.Redo() && edit.Asset().tracks.front().sections.size() == 2,
			"Mapped split was not one Undo/Redo transaction")) return false;
		const auto repeatTick = cut + 11;
		const auto repeatedActive = map(source, repeatTick).active;
		const auto repeatedState = edit.Document()->sourceDocument.CurrentStateId();
		const auto secondCut = edit.SplitSection("probe-track", split.objectId, repeatTick);
		if (!ExpectTimeline(secondCut.success == repeatedActive && (repeatedActive ||
			edit.Document()->sourceDocument.CurrentStateId() == repeatedState),
			"Repeated split did not respect the active source interval atomically")) return false;
		if (repeatedActive)
		{
			const auto third = edit.Asset().tracks.front().sections.back();
			for (auto tick = repeatTick; tick < source.startTick + source.durationTicks; ++tick)
			{
				const auto a = map(source, tick), b = map(third, tick);
				if (!ExpectTimeline(a.active == b.active && (!a.active || (a.localTick == b.localTick && a.reversed == b.reversed)),
					"Repeated split changed its source-clock phase")) return false;
			}
		}
		if (!ExpectTimeline(static_cast<bool>(edit.ReplaceAsset(asset)), "Mapped scale fixture could not reload")) return false;
		const auto resplit = edit.SplitSection("probe-track", "probe-section", cut);
		if (!ExpectTimeline(resplit && edit.ScaleSection("probe-track", resplit.objectId, halves.back().durationTicks * 2),
			"A phase-shifted section could not scale")) return false;
		const auto scaled = edit.Asset().tracks.front().sections.back();
		for (VansTimelineTick local = 0; local < halves.back().durationTicks; ++local)
		{
			const auto a = map(halves.back(), cut + local), b = map(scaled, cut + local * 2);
			if (!ExpectTimeline(a.active == b.active && (!a.active || (a.localTick == b.localTick && a.reversed == b.reversed)),
				"Scaling a split section changed its source start or samples")) return false;
		}
		if (!ExpectTimeline(edit.ReplaceAsset(asset) && edit.TrimSection("probe-track", "probe-section", source.startTick + 7, source.durationTicks - 7),
			"Mapped trim rejected a valid source offset")) return false;
		const auto trimmed = edit.Asset().tracks.front().sections.front();
		for (auto tick = trimmed.startTick; tick < trimmed.startTick + trimmed.durationTicks; ++tick)
		{
			const auto a = map(source, tick), b = map(trimmed, tick);
			if (!ExpectTimeline(a.active == b.active && (!a.active || (a.localTick == b.localTick && a.reversed == b.reversed)),
				"Trim changed the retained source samples")) return false;
		}
		++cases;
	}
	auto originAsset=MakeProbeAsset(); originAsset.tracks.front().sections.front().playRate=.1;
	if(!ExpectTimeline(edit.ReplaceAsset(originAsset).success,"Trim-back origin fixture could not load")) return false;
	const auto originFirst=edit.SplitSection("probe-track","probe-section",1);
	const auto originSecond=originFirst ? edit.SplitSection("probe-track",originFirst.objectId,6) : TimelineEditResult{};
	if(!ExpectTimeline(originSecond && edit.TrimSection("probe-track",originSecond.objectId,0,1000),
		"Decimal split roundoff prevented restoring the original source start")) return false;
	const auto originSections=edit.Asset().tracks.front().sections;
	const auto restored=std::find_if(originSections.begin(),originSections.end(),[&](const auto& section){return section.id==originSecond.objectId;});
	if(!ExpectTimeline(restored!=originSections.end() && restored->sourceOffsetTicks==0.0 && !std::signbit(restored->sourceOffsetTicks),
		"Restored source origin did not retain canonical positive zero")) return false;
	for(VansTimelineTick tick=0;tick<1000;++tick)
		if(!ExpectTimeline(map(*restored,tick).localTick==map(originAsset.tracks.front().sections.front(),tick).localTick,
			"Trimming a repeated split back to its origin changed the source clock")) return false;
	if (!ExpectTimeline(edit.ReplaceAsset(saved).success, "Source-phase matrix did not restore the caller document")) return false;
	std::cout << "TIMELINE_SOURCE_PHASE_PASS cases=" << cases << " samples=" << samples
		<< " rates=8 reverse=2 modes=3 offsets=3 spans=explicit+implicit history=atomic codec=compiled repeated_split=1 scale_after_split=1 trim=preserved trim_back_origin=1000\n";
	return true;
}

bool TestTimelineEditorInteractionContract()
{
	auto& registry = Vans::VansAssetDocumentRegistry::Get();
	struct CloseDocuments { ~CloseDocuments() { Vans::VansAssetDocumentRegistry::Get().Clear(); } } cleanup;
	const auto path = std::filesystem::temp_directory_path() / "TimelineEditorInteraction.vtimeline";
	auto asset = MakeProbeAsset();
	Vans::VansTimelineRange range;
	range.id = "probe-range";
	range.startTick = 200;
	range.endTick = 450;
	asset.tracks.front().sections.front().ranges.push_back(range);
	std::string error;
	const auto document = registry.CreateInMemory(path, Vans::VansTimelineSerialization::EncodeSerialized(asset),
		Vans::VansSerializedValue::Object({}), false, error);
	Vans::VansTimelineEditService edit;
	if (!ExpectTimeline(document && edit.Open(path) && edit.BeginInteraction(),
		"Timeline editor interaction could not begin on an open document")) return false;
	if (!ExpectTimeline(static_cast<bool>(edit.MoveSection("probe-track", "probe-section", 100)),
		"Timeline editor section move was rejected")) return false;
	if (!ExpectTimeline(static_cast<bool>(edit.TrimSection("probe-track", "probe-section", 100, 800)),
		"Timeline editor section trim was rejected")) return false;
	if (!ExpectTimeline(static_cast<bool>(edit.AddKey("probe-track", "probe-section", 0,
		{ "probe-key-2", 400, Vans::VansTimelineVec3{ { 4.0, 5.0, 6.0 } },
			Vans::VansTimelineInterpolation::Linear })),
		"Timeline editor key insertion was rejected")) return false;
	if (!ExpectTimeline(static_cast<bool>(edit.MoveKey("probe-track", "probe-section", 0, "probe-key", 120)),
		"Timeline editor key move was rejected")) return false;
	const auto& edited = edit.Asset();
	if (!ExpectTimeline(edited.tracks.size() == 1 && edited.tracks.front().sections.size() == 1,
		"Timeline editor interaction changed track topology unexpectedly")) return false;
	const auto& section = edited.tracks.front().sections.front();
	if (!ExpectTimeline(section.startTick == 100 && section.durationTicks == 800 &&
		section.channels.size() == 1 && section.channels.front().keys.size() == 2,
		"Timeline editor section/key edits did not persist in the working copy")) return false;
	const auto moved = std::find_if(section.channels.front().keys.begin(),
		section.channels.front().keys.end(), [](const auto& key) { return key.id == "probe-key"; });
	if (!ExpectTimeline(moved != section.channels.front().keys.end() && moved->tick == 120,
		"Timeline editor key move did not update the requested key")) return false;
	if (!ExpectTimeline(static_cast<bool>(edit.CancelInteraction()), "Timeline editor interaction did not cancel cleanly")) return false;
	if (!ExpectTimeline(!edit.IsInteracting(), "Timeline editor interaction remained active after cancel")) return false;

	const auto copiedSection = edit.Asset().tracks.front().sections.front();
	const auto pasted = edit.PasteSection("probe-track", copiedSection, asset.durationTicks);
	if (!ExpectTimeline(pasted.success, pasted.message.c_str())) return false;
	const auto& sections = edit.Asset().tracks.front().sections;
	const auto copy = std::find_if(sections.begin(), sections.end(),
		[&](const auto& item) { return item.id == pasted.objectId; });
	if (!ExpectTimeline(copy != sections.end() &&
		copy->startTick == asset.durationTicks - copiedSection.durationTicks &&
		copy->ranges.front().id != range.id && copy->ranges.front().endTick == range.endTick &&
		copy->channels.front().id != copiedSection.channels.front().id &&
		copy->channels.front().keys.front().id != copiedSection.channels.front().keys.front().id,
		"Timeline paste did not preserve values and allocate nested identities")) return false;
	if (!ExpectTimeline(edit.Undo().success && edit.Asset().tracks.front().sections.size() == 1,
		"Timeline paste did not undo in one command")) return false;

	auto rippleAsset = edit.Asset();
	auto& clips = rippleAsset.tracks.front().sections;
	clips.front().durationTicks = 500;
	const auto initialPayload = clips.front().channels.front().keys.front().value;
	auto following = clips.front();
	following.id = "ripple-next";
	following.startTick = 600;
	following.durationTicks = 200;
	following.channels.front().id = "ripple-next-channel";
	following.channels.front().keys.front().id = "ripple-next-key";
	following.ranges.clear();
	clips.push_back(following);
	if (!ExpectTimeline(edit.ReplaceAsset(std::move(rippleAsset)).success,
		"Timeline ripple fixture could not be staged")) return false;
	if (!ExpectTimeline(edit.RippleMoveSection("probe-track", "probe-section", 100).success &&
		edit.Asset().tracks.front().sections.back().startTick == 700,
		"Timeline ripple move did not move the following section")) return false;
	if (!ExpectTimeline(edit.RippleTrimSection("probe-track", "probe-section", 100, 450).success &&
		edit.Asset().tracks.front().sections.back().startTick == 650 &&
		edit.Asset().tracks.front().sections.front().ranges.front().id == range.id &&
		Vans::VansTimelineValuesEqual(
			edit.Asset().tracks.front().sections.front().channels.front().keys.front().value, initialPayload),
		"Timeline ripple trim did not preserve nested data and move the following section")) return false;
	const auto validRippleRevision = document->sourceDocument.CurrentStateId();
	if (!ExpectTimeline(!edit.RippleTrimSection("probe-track", "probe-section", 100, 400) &&
		document->sourceDocument.CurrentStateId() == validRippleRevision &&
		edit.Asset().tracks.front().sections.back().startTick == 650,
		"An invalid ripple trim changed the following sections or the history")) return false;
	auto lockedRipple = edit.Asset();
	lockedRipple.tracks.front().sections.back().locked = true;
	if (!ExpectTimeline(edit.ReplaceAsset(std::move(lockedRipple)).success &&
		!edit.RippleMoveSection("probe-track", "probe-section", 200) &&
		edit.Asset().tracks.front().sections.front().startTick == 100,
		"Ripple move bypassed the lock on a following section")) return false;
	if (!ExpectTimeline(edit.Undo().success && edit.Undo().success &&
		edit.Asset().tracks.front().sections.back().startTick == 700 &&
		edit.Redo().success && edit.Asset().tracks.front().sections.back().startTick == 650,
		"Ripple trim did not preserve atomic Undo/Redo")) return false;
	if (!ExpectTimeline(edit.SlipSection("probe-track", "probe-section", 25).success &&
		edit.Asset().tracks.front().sections.front().sourceInTick == 25 &&
		edit.Asset().tracks.front().sections.front().sourceOutTick == 1025 &&
		edit.Asset().tracks.front().sections.front().startTick == 100 &&
		edit.Asset().tracks.front().sections.back().startTick == 650,
		"Timeline source slip changed the timeline placement or the source interval size")) return false;
	if (!ExpectTimeline(!edit.SlipSection("probe-track", "probe-section", std::numeric_limits<Vans::VansTimelineTick>::max()),
		"Timeline source slip accepted an overflowing source interval")) return false;

	auto splitAsset = asset;
	auto& splitSource = splitAsset.tracks.front().sections.front();
	splitSource.channels.front().keys.push_back({ "probe-tail-key", 900,
		Vans::VansTimelineVec3{{ 9.0, 5.0, 2.0 }}, Vans::VansTimelineInterpolation::Linear });
	splitSource.channels.front().keys.front().interpolation = Vans::VansTimelineInterpolation::Auto;
	splitSource.easeInTicks = 100;
	splitSource.easeOutTicks = 100;
	if (!ExpectTimeline(edit.ReplaceAsset(splitAsset).success,
		"Timeline split fixture could not be staged")) return false;
	const auto splitRevision = document->sourceDocument.CurrentStateId();
	if (!ExpectTimeline(!edit.SplitSection("probe-track", "probe-section", 50) &&
		document->sourceDocument.CurrentStateId() == splitRevision,
		"Timeline split accepted a position inside a fade")) return false;
	const auto split = edit.SplitSection("probe-track", "probe-section", 400);
	const auto& halves = edit.Asset().tracks.front().sections;
	if (!ExpectTimeline(split.success && halves.size() == 2 &&
		halves.front().id == splitSource.id && halves.back().id == split.objectId &&
		halves.front().ranges.front().endTick == 400 && halves.back().ranges.front().endTick == 50 &&
		halves.front().ranges.front().id != halves.back().ranges.front().id &&
		halves.front().channels.front().keys.back().id == "probe-tail-key" &&
		halves.back().channels.front().keys.back().id != "probe-tail-key",
		"Timeline split lost nested values or reused right-side identities")) return false;
	const auto sampleAt = [](const Vans::VansTimelineSection& section, Vans::VansTimelineTick tick)
	{
		const auto sampled = Vans::VansTimelineSectionTimeMapper::Map(tick,
			section.startTick, section.durationTicks, section.sourceInTick, section.sourceOutTick,
			section.playRate, section.reverse, section.loopMode, section.loopCount, section.sourceOffsetTicks);
		return sampled.active ? Vans::VansTimelineEvaluator::SampleChannel(section.channels.front(), sampled.localTick)
			: std::nullopt;
	};
	for (Vans::VansTimelineTick tick = 0; tick < splitSource.durationTicks; ++tick)
	{
		const auto originalValue = sampleAt(splitSource, tick);
		const auto splitValue = sampleAt(tick < 400 ? halves.front() : halves.back(), tick);
		if (!ExpectTimeline(originalValue && splitValue && Vans::VansTimelineValuesEqual(*originalValue, *splitValue),
			"Timeline split changed the source sample")) return false;
	}
	if (!ExpectTimeline(edit.Undo().success && edit.Asset().tracks.front().sections.size() == 1 &&
		edit.Redo().success && edit.Asset().tracks.front().sections.size() == 2,
		"Timeline split did not preserve atomic Undo and Redo")) return false;
	std::cout << "TIMELINE_SPLIT_SOURCE_PASS samples=1000 ranges=clipped ids=stable+new history=undo+redo\n";

	auto retimeAsset = asset;
	auto& retimeSource = retimeAsset.tracks.front().sections.front();
	retimeSource.durationTicks = 400;
	retimeSource.sourceInTick = 100;
	retimeSource.sourceOutTick = 500;
	retimeSource.easeInTicks = 20;
	retimeSource.easeOutTicks = 30;
	retimeSource.ranges.front().endTick = 350;
	retimeSource.channels.front().keys.front().tick = 100;
	retimeSource.channels.front().keys.front().interpolation = Vans::VansTimelineInterpolation::Linear;
	retimeSource.channels.front().keys.push_back({ "probe-retime-tail", 499,
		Vans::VansTimelineVec3{{ 9.0, 5.0, 2.0 }}, Vans::VansTimelineInterpolation::Linear });
	const auto& retimed = [&]() -> const Vans::VansTimelineSection&
	{
		return edit.Asset().tracks.front().sections.front();
	};
	if (!ExpectTimeline(edit.ReplaceAsset(retimeAsset) && edit.BeginInteraction() &&
		edit.ScaleSection("probe-track", "probe-section", 600) &&
		edit.ScaleSection("probe-track", "probe-section", 800) && edit.CommitInteraction() &&
		retimed().durationTicks == 800 && retimed().playRate == 0.5 &&
		retimed().sourceInTick == 100 && retimed().sourceOutTick == 500 &&
		retimed().easeInTicks == 40 && retimed().easeOutTicks == 60 &&
		retimed().ranges.front().startTick == 400 && retimed().ranges.front().endTick == 700 &&
		retimed().channels.front().keys.front().tick == 100 &&
		retimed().channels.front().keys.back().id == "probe-retime-tail" &&
		retimed().channels.front().keys.back().tick == 499,
		"Timeline scale compounded the interaction or changed stored source keys")) return false;
	for (Vans::VansTimelineTick tick = 0; tick < 400; ++tick)
	{
		const auto originalValue = sampleAt(retimeSource, tick);
		const auto scaledValue = sampleAt(retimed(), 2 * tick);
		if (!ExpectTimeline(originalValue && scaledValue && Vans::VansTimelineValuesEqual(*originalValue, *scaledValue),
			"Timeline scale changed a source sample")) return false;
	}
	if (!ExpectTimeline(edit.Undo() && retimed().durationTicks == 400 && edit.Redo() &&
		retimed().durationTicks == 800, "Timeline scale did not preserve atomic Undo and Redo")) return false;

	retimeSource.durationTicks = 300;
	retimeSource.sourceOutTick = 250;
	retimeSource.playRate = 0.5;
	retimeSource.loopMode = Vans::VansTimelineLoopMode::PingPong;
	retimeSource.ranges.front().endTick = 250;
	retimeSource.channels.front().keys.back().tick = 249;
	const auto mapAt = [&](Vans::VansTimelineTick tick)
	{
		const auto& section = retimed();
		return Vans::VansTimelineSectionTimeMapper::Map(tick, section.startTick, section.durationTicks,
			section.sourceInTick, section.sourceOutTick, section.playRate, section.reverse,
			section.loopMode, section.loopCount, section.sourceOffsetTicks);
	};
	if (!ExpectTimeline(edit.ReplaceAsset(retimeAsset) &&
		!edit.LoopExtendSection("probe-track", "probe-section", 299) &&
		edit.LoopExtendSection("probe-track", "probe-section", 750) &&
		retimed().loopMode == Vans::VansTimelineLoopMode::PingPong && retimed().loopCount == 3 &&
		mapAt(299).localTick == 249 && mapAt(300).reversed && mapAt(300).localTick == 249 &&
		mapAt(599).localTick == 100 && !mapAt(600).reversed && mapAt(600).localTick == 100 &&
		mapAt(749).active && mapAt(749).localTick == 174 && !mapAt(750).active &&
		edit.Undo() && retimed().loopCount == 1 && edit.Redo() && retimed().loopCount == 3,
		"Timeline loop extension changed the source interval, direction, or undo history")) return false;

	retimeSource.sourceOutTick = 0;
	retimeSource.loopMode = Vans::VansTimelineLoopMode::None;
	retimeSource.playRate = 1.0;
	if (!ExpectTimeline(edit.ReplaceAsset(retimeAsset) &&
		edit.LoopExtendSection("probe-track", "probe-section", 601) &&
		retimed().sourceOutTick == 400 && retimed().loopCount == 3 &&
		mapAt(299).localTick == 399 && mapAt(300).localTick == 100 && mapAt(600).localTick == 100,
		"Timeline loop extension grew an implicit source span instead of looping it")) return false;
	if (!ExpectTimeline(edit.SetTrackLocked("probe-track", true) &&
		!edit.ScaleSection("probe-track", "probe-section", 400) &&
		!edit.LoopExtendSection("probe-track", "probe-section", 700),
		"Timeline retiming bypassed the track lock")) return false;
	const auto overflowLoop = Vans::VansTimelineSectionTimeMapper::Map(4294967296ll, 0, 4294967297ll,
		0, 1, 1.0, false, Vans::VansTimelineLoopMode::Loop, 1, 0.0);
	if (!ExpectTimeline(!overflowLoop.active, "Timeline mapper narrowed an overflowing loop index")) return false;
	std::cout << "TIMELINE_RETIME_SOURCE_PASS samples=400 scale=interaction loops=source-span+pingpong history=undo+redo\n";

	if (!ExpectTimeline(edit.ReplaceAsset(asset).success, "Timeline clipboard fixture could not be restored")) return false;

	if (!ExpectTimeline(edit.SetTrackLocked("probe-track", true).success,
		"Timeline clipboard test could not lock the destination")) return false;
	const auto state = document->sourceDocument.CurrentStateId();
	if (!ExpectTimeline(!edit.PasteSection("probe-track", copiedSection, 0) &&
		document->sourceDocument.CurrentStateId() == state,
		"Timeline paste touched a locked destination")) return false;
	const auto pastedTrack = edit.PasteTrack(edit.Asset().tracks.front());
	if (!ExpectTimeline(pastedTrack.success && edit.Asset().tracks.size() == 2 &&
		edit.Asset().tracks.back().id == pastedTrack.objectId &&
		edit.Asset().tracks.back().sections.front().ranges.front().id != range.id,
		"Timeline track copy lost the nested range or reused its identity")) return false;
	if (!ExpectTimeline(edit.Undo().success && edit.Asset().tracks.size() == 1,
		"Timeline track paste did not undo in one command")) return false;

	Vans::VansTimelineBinding cameraBinding;
	cameraBinding.kind = Vans::VansTimelineBindingKind::SceneComponent;
	cameraBinding.targetGuid = "probe-entity";
	cameraBinding.componentGuid = "probe-camera";
	cameraBinding.componentType = "camera";
	const auto camera = edit.AddBinding(cameraBinding);
	const auto catalog = TimelineCatalog();
	if (!ExpectTimeline(camera && catalog && edit.Asset().bindings.size() == 2,
		"Timeline property test could not stage a camera component binding")) return false;
	const auto suggested = edit.PropertyAccessorsForBinding(edit.Asset().bindings.back());
	const auto beforeInvalid = document->sourceDocument.CurrentStateId();
	if (!ExpectTimeline(suggested.size() == 3 &&
		!edit.AddPropertyTrack(camera.objectId, "Transform.Position") &&
		!edit.AddPropertyTrack(camera.objectId, "Unknown.Property") &&
		document->sourceDocument.CurrentStateId() == beforeInvalid,
		"Timeline property picker included or created an incompatible accessor")) return false;
	for (const auto& accessor : catalog.propertyAccess->Descriptors())
	{
		const auto track = edit.AddPropertyTrack("probe-binding", accessor.stableName);
		const auto property = track ? edit.AddSection(track.objectId, {}) : Vans::TimelineEditResult{};
		const auto& created = edit.Asset().tracks.back();
		if (!ExpectTimeline(track && property && created.id == track.objectId &&
			created.sections.front().channels.size() == 1 &&
			created.sections.front().channels.front().type == accessor.valueType,
			"Timeline could not create a typed section from a registered property accessor")) return false;
	}
	const auto retargeted = edit.AddPropertyTrack("probe-binding", "Camera.FieldOfView");
	const auto propertySection = retargeted ? edit.AddSection(retargeted.objectId, {}) : Vans::TimelineEditResult{};
	if (!ExpectTimeline(retargeted && propertySection &&
		edit.SetPropertyTrackAccessor(retargeted.objectId, "Transform.Rotation") &&
		edit.Asset().tracks.back().sections.front().channels.front().type == Vans::VansTimelineValueType::Quaternion &&
		edit.Undo() &&
		edit.Asset().tracks.back().sections.front().channels.front().type == Vans::VansTimelineValueType::Float &&
		edit.AddKey(retargeted.objectId, propertySection.objectId, 0, { "property-value", 0, 55.0f }) &&
		edit.SetPropertyTrackAccessor(retargeted.objectId, "Camera.NearClip") &&
		edit.Asset().tracks.back().sections.front().channels.front().keys.front().id == "property-value",
		"Timeline property retarget did not keep channel types, keys, or history consistent")) return false;
	const auto keyedState = document->sourceDocument.CurrentStateId();
	if (!ExpectTimeline(!edit.SetPropertyTrackAccessor(retargeted.objectId, "Transform.Position") &&
		document->sourceDocument.CurrentStateId() == keyedState,
		"Timeline property retarget replaced a channel with incompatible keys")) return false;
	Vans::VansTimelineCompileOptions propertyOptions;
	propertyOptions.extensions = catalog.trackExtensions;
	if (!ExpectTimeline(static_cast<bool>(Vans::VansTimelineCompiler::Compile(edit.Asset(), propertyOptions)),
		"Registry-authored Timeline property tracks did not compile")) return false;
	std::cout << "TIMELINE_PROPERTY_AUTHORING_PASS accessors=" << catalog.propertyAccess->Descriptors().size()
		<< " camera_only=" << suggested.size() << " keyed_values=preserved incompatible=rejected\n";
	return TestTimelineExtensionFieldEditing(edit) && TestTimelineSourcePhaseEditing(edit) && TestTimelineCatalogAuthoring(edit);
}

bool TestTimelineCompileEvaluateContract()
{
	Vans::VansTimelineAsset asset = MakeProbeAsset();
	Vans::VansTimelineCompileOptions options;
	options.extensions = TimelineCatalog().trackExtensions;
	options.runtimeRegistryManifestHash = 0x123456789abcdef0ull;
	const Vans::VansTimelineCompileResult compiled = Vans::VansTimelineCompiler::Compile(asset, options);
	if (!ExpectTimeline(static_cast<bool>(compiled), compiled.diagnostics.empty()
		? "compile failed" : compiled.diagnostics.front().message.c_str())) return false;
	if (!ExpectTimeline(compiled.timeline->ContentHash() != 0 && compiled.timeline->RegistryManifestHash() != 0,
		"compiled Timeline does not carry stable manifests")) return false;
	Vans::VansTimelineCompileOptions changedRegistry = options;
	changedRegistry.runtimeRegistryManifestHash ^= 0x55aa55aa55aa55aaull;
	const auto recompiled = Vans::VansTimelineCompiler::Compile(asset, changedRegistry);
	if (!ExpectTimeline(recompiled &&
		recompiled.timeline->ContentHash() == compiled.timeline->ContentHash() &&
		recompiled.timeline->RegistryManifestHash() != compiled.timeline->RegistryManifestHash(),
		"runtime registry changes did not invalidate the compiled Timeline identity")) return false;
	Vans::VansTimelineBindingResolver bindings;
	bindings.SetRuntimeBindings({ { Vans::VansMakeStableId<Vans::VansTimelineBindingTag>("probe-binding"),
		{}, { 0, 1 }, 1 } });
	Vans::VansTimelineParameterBlock parameters;
	Vans::VansTimelineDiagnostics diagnostics;
	if (!parameters.Initialize(*compiled.timeline, {}, diagnostics)) return false;
	Vans::VansTimelineOutputArena arena;
	std::vector<Vans::VansTimelineEvaluationOutput> outputs;
	Vans::VansTimelineEvaluator::Evaluate(*compiled.timeline, Vans::VansTimelineEvaluationPhase::PostScript,
		{ { 0, 500, Vans::VansTimelineEvaluationReason::Playback,
			Vans::VansTimelineSeekPolicy::AllEdges, 1, 0, 1, false } }, parameters, bindings,
		{ 0, 1 }, { 0, 1 }, 0, arena, outputs, diagnostics);
	return ExpectTimeline(outputs.size() == 1 &&
		outputs.front().payload.As<Vans::VansTimelineSampleOutput>() != nullptr,
		"registry evaluator did not emit a typed output view");
}

bool TestTimelineGenericExtensionContract()
{
	Vans::VansTimelineTrackExtensionRegistry synthetic;
	Vans::VansTimelineTrackExtensionDescriptor parameterCurve;
	parameterCurve.stableName = "Test.ParameterCurve";
	parameterCurve.typeId = Vans::VansMakeStableId<Vans::VansTimelineTrackTypeTag>(
		parameterCurve.stableName);
	parameterCurve.displayName = "Parameter Curve";
	parameterCurve.category = "Test";
	parameterCurve.flags = Vans::VansTimelineContinuousTrackFlags();
	parameterCurve.binding = Vans::VansTimelineBindingRequirement::Required;
	parameterCurve.sourceSchema = {
		{ { Vans::VansMakeStableId<Vans::VansTimelineFieldTag>("parameterId"),
			"parameterId", Vans::VansTimelineValueType::Int64, std::int64_t{}, true, {} } },
		{ Vans::VansMakeTimelineChannelSchema("scale", Vans::VansTimelineValueType::Float, true) },
		false, false };
	parameterCurve.compile = CompileParameterCurve;
	parameterCurve.evaluate = EvaluateParameterCurve;
	parameterCurve.collectDependencies = CollectParameterCurveDependencies;
	parameterCurve.outputs.push_back({ Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(
		"Test.ParameterCurve.Output"), "Test.ParameterCurve.Output",
		sizeof(ParameterCurveOutput), alignof(ParameterCurveOutput), true });
	std::string error;
	if (!synthetic.Register(parameterCurve, error) || !synthetic.Seal(error)) return false;

	Vans::VansTimelineAsset syntheticAsset;
	syntheticAsset.durationTicks = 20;
	syntheticAsset.playbackRange = { 0, 20 };
	syntheticAsset.workRange = syntheticAsset.playbackRange;
	Vans::VansTimelineParameterDescriptor parameter;
	parameter.id = Vans::VansMakeStableId<Vans::VansTimelineParameterTag>("Test.Strength");
	parameter.name = "Strength";
	parameter.type = Vans::VansTimelineValueType::Float;
	parameter.defaultValue = 2.0f;
	syntheticAsset.parameters.push_back(parameter);
	Vans::VansTimelineBinding syntheticBinding;
	syntheticBinding.id = "synthetic-target";
	syntheticBinding.kind = Vans::VansTimelineBindingKind::RuntimeObject;
	syntheticAsset.bindings.push_back(syntheticBinding);
	Vans::VansTimelineTrack syntheticTrack;
	syntheticTrack.id = "parameter-track";
	syntheticTrack.type = Vans::VansTimelineTrackTypeRef::FromName("Test.ParameterCurve");
	syntheticTrack.bindingId = syntheticBinding.id;
	syntheticTrack.extensionData = Vans::VansSerializedValue::Object({
		{ "parameterId", Vans::VansSerializedValue::Int(
			static_cast<std::int64_t>(parameter.id.value)) } });
	Vans::VansTimelineSection syntheticSection;
	syntheticSection.id = "parameter-section";
	syntheticSection.durationTicks = 20;
	syntheticSection.sourceOutTick = 20;
	Vans::VansTimelineChannel scaleChannel;
	scaleChannel.id = "scale-channel";
	scaleChannel.name = "scale";
	scaleChannel.type = Vans::VansTimelineValueType::Float;
	scaleChannel.keys.push_back({ "scale-key", 0, 3.0f,
		Vans::VansTimelineInterpolation::Constant });
	syntheticSection.channels.push_back(std::move(scaleChannel));
	syntheticTrack.sections.push_back(std::move(syntheticSection));
	syntheticAsset.tracks.push_back(std::move(syntheticTrack));
	Vans::VansTimelineCompileOptions syntheticOptions;
	syntheticOptions.extensions = &synthetic;
	const auto syntheticCompiled = Vans::VansTimelineCompiler::Compile(
		syntheticAsset, syntheticOptions);
	if (!ExpectTimeline(static_cast<bool>(syntheticCompiled),
		"synthetic parameter extension failed compilation")) return false;
	const auto& compiledTrack = syntheticCompiled.timeline->Tracks(
		Vans::VansTimelineEvaluationPhase::PostScript).front();
	Vans::VansTimelineCompiledDataReader syntheticReader(
		syntheticCompiled.timeline->CompiledBytes(), syntheticCompiled.timeline->CompiledValues());
	const auto* compiledParameter = syntheticReader.Read<ParameterCurveCompiled>(
		compiledTrack.extensionData);
	if (!ExpectTimeline(compiledParameter && compiledParameter->parameterSlot == 0,
		"ParameterId was not compiled to a parameter slot")) return false;
	Vans::VansTimelineDiagnostics dependencyDiagnostics;
	const auto dependencies = Vans::VansTimelineDependencyBuilder::CollectDirect(
		syntheticAsset, synthetic, dependencyDiagnostics);
	const auto editorDescriptors = Vans::VansTimelineTrackDescriptorRegistry::Build(synthetic);
	if (!ExpectTimeline(dependencies.size() == 1 &&
		dependencies.front().stableType == "Test.TypedSink" && editorDescriptors.size() == 1 &&
		editorDescriptors.front().stableName == "Test.ParameterCurve" &&
		editorDescriptors.front().supportsChannels,
		"extension dependency or editor metadata was not derived from its registry")) return false;
	auto sink = std::make_shared<ParameterCurveApplier>();
	Vans::VansTimelineApplierRegistry syntheticAppliers;
	if (!syntheticAppliers.Register(sink, error) || !syntheticAppliers.Seal(false, error)) return false;
	Vans::VansTimelineSessionService syntheticSessions(
		*TimelineCatalog().clocks, syntheticAppliers);
	Vans::VansTimelineSessionDesc syntheticDesc;
	syntheticDesc.timeline = syntheticCompiled.timeline;
	syntheticDesc.clockType = std::string(Vans::TimelineClockNames::Manual);
	const Vans::VansGenerationHandle runtimeTarget{ 11, 4 };
	syntheticDesc.runtimeBindings.push_back({
		Vans::VansMakeStableId<Vans::VansTimelineBindingTag>(syntheticBinding.id),
		Vans::VansMakeStableId<Vans::VansRuntimeObjectTypeTag>("Test.Target"), runtimeTarget, 9 });
	const auto syntheticCreated = syntheticSessions.Create(syntheticDesc);
	if (!syntheticCreated || !syntheticSessions.Play(syntheticCreated.handle)) return false;
	syntheticSessions.Advance(syntheticCreated.handle, 1.0 / 60000.0);
	syntheticSessions.Evaluate(syntheticCreated.handle,
		Vans::VansTimelineEvaluationPhase::PostScript);
	if (!ExpectTimeline(sink->targetHandle == runtimeTarget && std::abs(sink->value - 6.0f) < 0.001f,
		"typed parameter slot or injected runtime handle did not reach the external sink")) return false;
	if (!syntheticSessions.Release(syntheticCreated.handle)) return false;

	Vans::VansTimelineTrackExtensionRegistry missingExtension;
	Vans::VansTimelineTrackExtensionDescriptor placeholder;
	placeholder.stableName = "Test.Other";
	placeholder.typeId = Vans::VansMakeStableId<Vans::VansTimelineTrackTypeTag>(placeholder.stableName);
	placeholder.compile = Vans::VansCompileTimelineExtensionSchema;
	placeholder.evaluate = [](Vans::VansTimelineExtensionEvaluationContext&) {};
	if (!missingExtension.Register(std::move(placeholder), error) || !missingExtension.Seal(error)) return false;
	syntheticOptions.extensions = &missingExtension;
	const auto missingResult = Vans::VansTimelineCompiler::Compile(syntheticAsset, syntheticOptions);
	bool stableMissingError = false;
	for (const auto& diagnostic : missingResult.diagnostics)
		if (diagnostic.code == "Timeline.TrackExtensionMissing") stableMissingError = true;
	if (!ExpectTimeline(!missingResult && stableMissingError,
		"removing an extension did not produce a stable compile error")) return false;
	Vans::VansTimelineTrackExtensionRegistry nonReversibleRegistry;
	Vans::VansTimelineTrackExtensionDescriptor nonReversible = parameterCurve;
	nonReversible.stableName = "Test.NonReversible";
	nonReversible.typeId = Vans::VansMakeStableId<Vans::VansTimelineTrackTypeTag>(
		nonReversible.stableName);
	nonReversible.flags = nonReversible.flags &
		static_cast<Vans::VansTimelineTrackFlags>(~static_cast<std::uint32_t>(
			Vans::VansTimelineTrackFlags::Reversible));
	if (!nonReversibleRegistry.Register(std::move(nonReversible), error) ||
		!nonReversibleRegistry.Seal(error)) return false;
	Vans::VansTimelineAsset rollbackAsset = syntheticAsset;
	rollbackAsset.tracks.front().type = Vans::VansTimelineTrackTypeRef::FromName(
		"Test.NonReversible");
	Vans::VansTimelineCompileOptions rollbackOptions;
	rollbackOptions.extensions = &nonReversibleRegistry;
	rollbackOptions.validation.rollbackCapable = true;
	const auto rollback = Vans::VansTimelineCompiler::Compile(rollbackAsset, rollbackOptions);
	bool rollbackBlocked = false;
	for (const auto& diagnostic : rollback.diagnostics)
		if (diagnostic.code == "Timeline.NonReversiblePath") rollbackBlocked = true;
	if (!ExpectTimeline(!rollback && rollbackBlocked,
		"rollback-capable compile did not block a non-reversible extension")) return false;

	Vans::VansTimelineAsset asset;
	asset.durationTicks = 20;
	asset.playbackRange = { 0, 20 };
	asset.workRange = asset.playbackRange;
	Vans::VansTimelineTrack track;
	track.id = "ui-track";
	track.type = Vans::VansTimelineTrackTypeRef::FromName(std::string(Vans::TimelineNames::UIState));
	track.extensionData = Vans::VansSerializedValue::Object({
		{ "screen", Vans::VansSerializedValue::String("HUD") },
		{ "targetKind", Vans::VansSerializedValue::String("Screen") },
		{ "element", Vans::VansSerializedValue::String("") },
		{ "descriptorId", Vans::VansSerializedValue::String("") },
		{ "valueType", Vans::VansSerializedValue::String("Float") } });
	Vans::VansTimelineSection section;
	section.id = "ui-section";
	section.durationTicks = 20;
	section.sourceOutTick = 20;
	section.extensionData = Vans::VansSerializedValue::Object({
		{ "valueType", Vans::VansSerializedValue::String("Int32") } });
	Vans::VansTimelineChannel channel;
	channel.id = "ui-value";
	channel.name = "value";
	channel.type = Vans::VansTimelineValueType::Int32;
	channel.keys.push_back({ "ui-value-key", 0, std::int32_t{ 7 },
		Vans::VansTimelineInterpolation::Constant });
	section.channels.push_back(std::move(channel));
	track.sections.push_back(std::move(section));
	asset.tracks.push_back(std::move(track));
	Vans::VansTimelineCompileOptions options;
	options.extensions = TimelineCatalog().trackExtensions;
	const auto compiled = Vans::VansTimelineCompiler::Compile(asset, options);
	if (!ExpectTimeline(static_cast<bool>(compiled), compiled.diagnostics.empty()
		? "dynamic-channel compile failed" : compiled.diagnostics.front().message.c_str())) return false;
	const auto& runtimeTrack = compiled.timeline->Tracks(
		Vans::VansTimelineEvaluationPhase::PostScript).front();
	Vans::VansTimelineCompiledDataReader reader(
		compiled.timeline->CompiledBytes(), compiled.timeline->CompiledValues());
	const auto* inheritedScreen = reader.ValueAt(runtimeTrack.sections.front().extensionData, 0);
	const auto* trackType = reader.ValueAt(runtimeTrack.extensionData, 4);
	const auto* sectionType = reader.ValueAt(runtimeTrack.sections.front().extensionData, 4);
	if (!ExpectTimeline(inheritedScreen && std::get<std::string>(*inheritedScreen) == "HUD" &&
		trackType && std::get<std::string>(*trackType) == "Float" && sectionType &&
		std::get<std::string>(*sectionType) == "Int32",
		"section extension override did not preserve inherited fields")) return false;

	Vans::VansTimelineAsset missingChannel = asset;
	missingChannel.tracks.front().sections.front().channels.clear();
	const auto missing = Vans::VansTimelineCompiler::Compile(missingChannel, options);
	bool foundRequiredError = false;
	for (const auto& diagnostic : missing.diagnostics)
		if (diagnostic.code == "Timeline.RequiredChannelMissing") foundRequiredError = true;
	if (!ExpectTimeline(!missing && foundRequiredError,
		"required extension channel was not enforced")) return false;

	Vans::VansTimelineAsset reverseMedia;
	reverseMedia.durationTicks = 20;
	reverseMedia.playbackRange = { 0, 20 };
	reverseMedia.workRange = reverseMedia.playbackRange;
	Vans::VansTimelineBinding mediaBinding;
	mediaBinding.id = "media-binding";
	mediaBinding.targetGuid = "media-target";
	reverseMedia.bindings.push_back(mediaBinding);
	Vans::VansTimelineTrack mediaTrack;
	mediaTrack.id = "media-track";
	mediaTrack.type = Vans::VansTimelineTrackTypeRef::FromName(std::string(Vans::TimelineNames::Media));
	mediaTrack.bindingId = mediaBinding.id;
	mediaTrack.extensionData = Vans::VansSerializedValue::Object({
		{ "syncMode", Vans::VansSerializedValue::String("TimelineClock") } });
	Vans::VansTimelineSection mediaSection;
	mediaSection.id = "media-section";
	mediaSection.durationTicks = 20;
	mediaSection.sourceOutTick = 20;
	mediaSection.reverse = true;
	mediaTrack.sections.push_back(std::move(mediaSection));
	reverseMedia.tracks.push_back(std::move(mediaTrack));
	const auto reverse = Vans::VansTimelineCompiler::Compile(reverseMedia, options);
	bool foundReverseError = false;
	for (const auto& diagnostic : reverse.diagnostics)
		if (diagnostic.code == "Timeline.ReverseUnsupported") foundReverseError = true;
	return ExpectTimeline(!reverse && foundReverseError,
		"unsupported reverse playback was not rejected by the extension contract");
}

bool TestTimelinePointAndRangeContract()
{
	Vans::VansTimelineTrackExtensionRegistry extensions;
	std::string error;
	if (!extensions.Register(Vans::VansMakeTimelinePointExtension(
		"Test.Point", "Point", "Test", Vans::VansTimelineEvaluationPhase::PostScript,
		Vans::VansTimelineBindingRequirement::None, {}), error) || !extensions.Seal(error))
		return false;
	Vans::VansTimelineAsset asset;
	asset.durationTicks = 10;
	asset.playbackRange = { 0, 10 };
	asset.workRange = asset.playbackRange;
	Vans::VansTimelineTrack track;
	track.id = "point-track";
	track.type = Vans::VansTimelineTrackTypeRef::FromName("Test.Point");
	track.extensionData = Vans::VansSerializedValue::Object({});
	Vans::VansTimelineSection section;
	section.id = "point-section";
	section.durationTicks = 1;
	section.sourceOutTick = 1;
	track.sections.push_back(std::move(section));
	asset.tracks.push_back(std::move(track));
	Vans::VansTimelineCompileOptions options;
	options.extensions = &extensions;
	const auto compiled = Vans::VansTimelineCompiler::Compile(asset, options);
	if (!ExpectTimeline(static_cast<bool>(compiled), "point Timeline failed compilation")) return false;
	auto applier = std::make_shared<ProbePointApplier>();
	applier->type = Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>("Test.Point.Output");
	Vans::VansTimelineApplierRegistry appliers;
	if (!appliers.Register(applier, error) || !appliers.Seal(false, error)) return false;
	Vans::VansTimelineSessionService sessions(*TimelineCatalog().clocks, appliers);
	Vans::VansTimelineSessionDesc desc;
	desc.timeline = compiled.timeline;
	desc.clockType = std::string(Vans::TimelineClockNames::Manual);
	const auto created = sessions.Create(desc);
	if (!created || !sessions.ConfigurePlayback(created.handle, 1.0, 1,
		Vans::VansTimelineLoopMode::Loop, 3) || !sessions.Play(created.handle)) return false;
	sessions.Advance(created.handle, 1.0 / 60000.0);
	sessions.Evaluate(created.handle, Vans::VansTimelineEvaluationPhase::PostScript);
	if (!ExpectTimeline(applier->applyCount == 1 && applier->releaseCount == 1,
		"start-tick point output did not fire once and release immediately")) return false;
	sessions.Advance(created.handle, 10.0 / 60000.0);
	sessions.Evaluate(created.handle, Vans::VansTimelineEvaluationPhase::PostScript);
	const auto view = sessions.Query(created.handle);
	if (!ExpectTimeline(applier->applyCount == 2 && applier->releaseCount == 2 &&
		view && view->tick == 1,
		"loop-start point output or loop clock remapping is wrong")) return false;

	Vans::VansCompiledTimelineSection rangeSection;
	rangeSection.startTick = 0;
	rangeSection.durationTicks = 10;
	rangeSection.active = true;
	rangeSection.ranges.push_back({ "range", 0, 5, {} });
	Vans::VansTimelineTraversalSegment traversal;
	traversal.previousTick = 0;
	traversal.currentTick = 1;
	traversal.seekPolicy = Vans::VansTimelineSeekPolicy::AllEdges;
	traversal.includesPreviousEndpoint = true;
	const auto crossings = Vans::VansTimelineEvaluator::CrossRanges(rangeSection, traversal);
	if (!ExpectTimeline(crossings.size() == 2 &&
		crossings[0].edge == Vans::VansTimelineRangeEdge::Enter &&
		crossings[1].edge == Vans::VansTimelineRangeEdge::Update,
		"range starting at playback origin did not enter and update")) return false;
	traversal.previousTick = -1;
	traversal.currentTick = 6;
	traversal.includesPreviousEndpoint = false;
	const auto forwardJump = Vans::VansTimelineEvaluator::CrossRanges(rangeSection, traversal);
	if (!ExpectTimeline(forwardJump.size() == 2 &&
		forwardJump[0].edge == Vans::VansTimelineRangeEdge::Enter &&
		forwardJump[1].edge == Vans::VansTimelineRangeEdge::Exit,
		"forward traversal across an entire range did not emit enter/exit")) return false;
	traversal.previousTick = 6;
	traversal.currentTick = -1;
	traversal.playbackDirection = -1;
	const auto reverseJump = Vans::VansTimelineEvaluator::CrossRanges(rangeSection, traversal);
	if (!ExpectTimeline(reverseJump.size() == 2 &&
		reverseJump[0].edge == Vans::VansTimelineRangeEdge::Enter &&
		reverseJump[1].edge == Vans::VansTimelineRangeEdge::Exit,
		"reverse traversal across an entire range did not emit enter/exit")) return false;
	traversal.previousTick = 2;
	traversal.currentTick = 2;
	traversal.playbackDirection = 1;
	traversal.seekPolicy = Vans::VansTimelineSeekPolicy::RebuildActive;
	const auto rebuilt = Vans::VansTimelineEvaluator::CrossRanges(rangeSection, traversal);
	if (!ExpectTimeline(rebuilt.size() == 1 && rebuilt.front().edge == Vans::VansTimelineRangeEdge::Update,
		"range seek rebuild did not emit the active update state")) return false;
	return sessions.Release(created.handle);
}

bool TestTimelineExternalClockContract()
{
	Vans::VansTimelineCompileOptions options;
	options.extensions = TimelineCatalog().trackExtensions;
	const auto compiled = Vans::VansTimelineCompiler::Compile(MakeProbeAsset(), options);
	if (!compiled) return false;
	auto applier = std::make_shared<ProbeSampleApplier>();
	applier->m_Type = Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(
		std::string(Vans::TimelineNames::Transform) + ".Output");
	Vans::VansTimelineApplierRegistry appliers;
	std::string error;
	if (!appliers.Register(applier, error) || !appliers.Seal(false, error)) return false;
	auto clock = std::make_shared<Vans::VansTimelineOwnedClockSource>();
	const Vans::VansTimelineClockHandle clockHandle = clock->Create();
	Vans::VansTimelineSessionService sessions(*TimelineCatalog().clocks, appliers);
	Vans::VansTimelineSessionDesc desc;
	desc.timeline = compiled.timeline;
	desc.externalClock = clock;
	desc.externalClockHandle = clockHandle;
	desc.runtimeBindings = { { Vans::VansMakeStableId<Vans::VansTimelineBindingTag>("probe-binding"),
		Vans::VansMakeStableId<Vans::VansRuntimeObjectTypeTag>("Test.ExternalClockTarget"),
		{ 3, 5 }, 1 } };
	const auto created = sessions.Create(desc);
	if (!created || !sessions.Play(created.handle)) return false;
	clock->SetAbsolute(clockHandle, 250, false);
	sessions.Advance(created.handle, 1.0);
	sessions.Evaluate(created.handle, Vans::VansTimelineEvaluationPhase::PostScript);
	const auto absolute = sessions.Query(created.handle);
	if (!ExpectTimeline(absolute && absolute->tick == 250 && applier->applyCount == 1,
		"external absolute clock did not drive the session")) return false;
	clock->SetAbsolute(clockHandle, 700, true);
	sessions.Advance(created.handle, 1.0);
	sessions.Evaluate(created.handle, Vans::VansTimelineEvaluationPhase::PostScript);
	const auto corrected = sessions.Query(created.handle);
	if (!ExpectTimeline(corrected && corrected->tick == 700 && corrected->clockSerial > absolute->clockSerial &&
		applier->applyCount == 2,
		"external clock correction did not rebuild at its absolute tick")) return false;
	if (!sessions.Release(created.handle)) return false;
	return clock->Release(clockHandle);
}

bool TestTimelineSessionContract()
{
	Vans::VansTimelineCompileOptions options;
	options.extensions = TimelineCatalog().trackExtensions;
	const auto compiled = Vans::VansTimelineCompiler::Compile(MakeProbeAsset(), options);
	if (!compiled) return false;
	auto applier = std::make_shared<ProbeSampleApplier>();
	applier->m_Type = Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(
		std::string(Vans::TimelineNames::Transform) + ".Output");
	Vans::VansTimelineApplierRegistry appliers;
	std::string error;
	if (!appliers.Register(applier, error) || !appliers.Seal(false, error)) return false;
	Vans::VansTimelineSessionService sessions(*TimelineCatalog().clocks, appliers);
	Vans::VansTimelineSessionDesc desc;
	desc.timeline = compiled.timeline;
	desc.kind = Vans::VansTimelineSessionKind::External;
	desc.clockType = std::string(Vans::TimelineClockNames::Manual);
	desc.runtimeBindings = { { Vans::VansMakeStableId<Vans::VansTimelineBindingTag>("probe-binding"),
		{}, { 0, 1 }, 1 } };
	const auto created = sessions.Create(desc);
	if (!ExpectTimeline(static_cast<bool>(created), created.error.c_str())) return false;
	if (!ExpectTimeline(sessions.ConfigurePlayback(created.handle, 1.0, 1,
		Vans::VansTimelineLoopMode::None), "playback configuration failed")) return false;
	if (!ExpectTimeline(sessions.Play(created.handle), "session play failed")) return false;
	sessions.Advance(created.handle, 0.005);
	sessions.Evaluate(created.handle, Vans::VansTimelineEvaluationPhase::PostScript);
	if (!(applier->applyCount == 1 && applier->restoreCount == 0 && applier->value == 1.0))
	{
		std::cerr << "[TimelineRefactor] applyCount=" << applier->applyCount
			<< " restoreCount=" << applier->restoreCount << " value=" << applier->value;
		for (const auto& diagnostic : sessions.Diagnostics())
			std::cerr << " diagnostic=" << diagnostic.code << ':' << diagnostic.message;
		std::cerr << '\n';
		return false;
	}
	sessions.Evaluate(created.handle, Vans::VansTimelineEvaluationPhase::Camera);
	if (!ExpectTimeline(applier->restoreCount == 0 && applier->value == 1.0,
		"Camera phase released an active PostScript writer")) return false;
	const Vans::VansTimelineSessionHandle stale = created.handle;
	if (!ExpectTimeline(sessions.Release(created.handle), "session release failed")) return false;
	return ExpectTimeline(!sessions.Query(stale) && applier->restoreCount == 1 && applier->value == 0.0,
		"generation-safe session release or restore failed");
}

bool TestTimelineSessionFailureTransactionContract()
{
	Vans::VansTimelineAsset asset = MakeProbeAsset();
	Vans::VansTimelineTrack failingTrack = asset.tracks.front();
	failingTrack.id = "failing-probe-track";
	failingTrack.sections.front().id = "failing-probe-section";
	failingTrack.sections.front().channels.front().id = "failing-probe-channel";
	failingTrack.sections.front().channels.front().keys.front().id = "failing-probe-key";
	asset.tracks.push_back(std::move(failingTrack));
	Vans::VansTimelineCompileOptions options;
	options.extensions = TimelineCatalog().trackExtensions;
	const auto compiled = Vans::VansTimelineCompiler::Compile(asset, options);
	if (!ExpectTimeline(static_cast<bool>(compiled),
		"failure transaction Timeline failed compilation")) return false;
	auto applier = std::make_shared<ProbeSampleApplier>();
	applier->m_Type = Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(
		std::string(Vans::TimelineNames::Transform) + ".Output");
	applier->failTrackId = "failing-probe-track";
	Vans::VansTimelineApplierRegistry appliers;
	std::string error;
	if (!appliers.Register(applier, error) || !appliers.Seal(false, error)) return false;
	Vans::VansTimelineSessionService sessions(*TimelineCatalog().clocks, appliers);
	Vans::VansTimelineSessionDesc desc;
	desc.timeline = compiled.timeline;
	desc.clockType = std::string(Vans::TimelineClockNames::Manual);
	desc.runtimeBindings = { { Vans::VansMakeStableId<Vans::VansTimelineBindingTag>("probe-binding"),
		{}, { 0, 1 }, 1 } };
	const auto created = sessions.Create(desc);
	if (!created || !sessions.Play(created.handle)) return false;
	sessions.Advance(created.handle, 1.0 / 60000.0);
	sessions.Evaluate(created.handle, Vans::VansTimelineEvaluationPhase::PostScript);
	const auto failed = sessions.Query(created.handle);
	if (!ExpectTimeline(failed && failed->state == Vans::VansTimelinePlayerState::Error,
		"partial phase failure did not fail its Session")) return false;
	if (!ExpectTimeline(applier->applyCount == 1 && applier->restoreCount == 1 &&
		applier->value == 0.0,
		"partial phase failure leaked a writer or pre-animated state")) return false;
	if (!sessions.Release(created.handle)) return false;

	const auto makeComponent = [](const char* id, const char* type)
	{
		return Vans::SceneJson{ { "id", id }, { "type", type }, { "version", 1 },
			{ "enabled", true }, { "data", Vans::SceneJson::object() } };
	};
	Vans::SceneJson entity = {
		{ "id", "694246fd-a221-47de-b6c2-940a5cfe0823" }, { "name", "Timeline owner" }, { "parent", nullptr },
		{ "components", Vans::SceneJson::array({
			makeComponent("122451f3-09b3-418c-b36b-00b1ef7bf47f", "Transform"),
			makeComponent("097d7383-c0f6-4f52-9616-9a148d6397c3", "Timeline") }) }
	};
	if (!ExpectTimeline(Vans::VansSceneSchema::ValidateEntityGraph(Vans::SceneJson::array({ entity })).empty(),
		"scene rejected a single Timeline on an entity")) return false;
	entity["components"].push_back(makeComponent("f408508a-e129-4f95-951d-fd10e067a5bd", "Timeline"));
	if (!ExpectTimeline(!Vans::VansSceneSchema::ValidateEntityGraph(Vans::SceneJson::array({ entity })).empty(),
		"scene accepted two Timeline components on one entity")) return false;

	Vans::VansRuntimeWorld world;
	const auto owner = world.CreateEntity({ "probe-entity", "Timeline owner" });
	Vans::VansRuntimeTimelineComponent component;
	component.assetGuid = "probe-timeline";
	const auto handle = world.AddComponent(owner, Vans::VansRuntimeComponentType_Timeline,
		std::move(component), "probe-component");
	if (!handle.IsValid()) return false;
	Vans::VansTimelineRuntimeSystem runtime(*TimelineCatalog().clocks);
	runtime.RegisterWorld(&world);
	std::uint64_t generation = 1;
	int attempts = 0;
	runtime.SetAssetGenerationQuery([&](const std::string&, std::uint64_t& value)
	{
		value = generation;
		return true;
	});
	runtime.SetAssetLoader([&](const auto&, auto& result, std::string& loadError)
	{
		++attempts;
		if (generation == 2) { result = compiled.timeline; return true; }
		loadError = "Test invalid Timeline source";
		return false;
	});
	runtime.SyncTimelineComponents();
	runtime.SyncTimelineComponents();
	Vans::VansTimelinePlayerState state{};
	Vans::VansTimelineTick tick = -1;
	if (!ExpectTimeline(attempts == 1 && runtime.Diagnostics().size() == 1 &&
		runtime.GetComponentState(handle, state, tick) && state == Vans::VansTimelinePlayerState::Error && tick == 0,
		"failed component was retried on the next frame or did not expose Error")) return false;
	if (!ExpectTimeline(!runtime.PlayComponent(handle, true) && attempts == 2 && runtime.Diagnostics().size() == 1,
		"explicit Play did not retry once or repeated the same diagnostic")) return false;
	generation = 2;
	runtime.SyncTimelineComponents();
	if (!ExpectTimeline(attempts == 3 && runtime.Diagnostics().empty() &&
		runtime.GetComponentState(handle, state, tick) && state == Vans::VansTimelinePlayerState::Stopped,
		"a new asset revision did not recover the failed Timeline component")) return false;
	if (!ExpectTimeline(!runtime.SeekComponent(handle, 200) && !runtime.SeekComponent({}, 200) &&
		runtime.GetComponentState(handle, state, tick) && state == Vans::VansTimelinePlayerState::Stopped && tick == 0,
		"Runtime seek activated a stopped or missing component")) return false;
	if (!ExpectTimeline(runtime.PlayComponent(handle, true) && runtime.PauseComponent(handle) &&
		runtime.SeekComponent(handle, 200) && runtime.GetComponentState(handle, state, tick) &&
		state == Vans::VansTimelinePlayerState::Paused && tick == 200 &&
		runtime.SeekComponent(handle, 100) && runtime.GetComponentState(handle, state, tick) &&
		state == Vans::VansTimelinePlayerState::Paused && tick == 100 &&
		runtime.StopComponent(handle) && !runtime.SeekComponent(handle, 50),
		"Runtime component continuous seek failed forward/reverse, pause, or stop ownership")) return false;
	generation = 3;
	runtime.SyncTimelineComponents();
	if (!ExpectTimeline(attempts == 4 && runtime.Diagnostics().size() == 1 &&
		world.RemoveComponent(handle), "failed Timeline component could not be removed")) return false;
	runtime.SyncTimelineComponents();
	return ExpectTimeline(runtime.Diagnostics().empty() && !runtime.GetComponentState(handle, state, tick),
		"removed Timeline component retained its failure diagnostic");
}

bool TestTimelineStationaryContinuousContract()
{
	Vans::VansTimelineTrackExtensionRegistry extensions;
	std::string error;
	if (!extensions.Register(Vans::VansMakeTimelineSampleExtension(
		"Test.CameraContinuous", "Camera Continuous", "Test",
		Vans::VansTimelineEvaluationPhase::Camera,
		Vans::VansTimelineBindingRequirement::Required,
		Vans::VansTimelineContinuousTrackFlags(),
		{ {}, { Vans::VansMakeTimelineChannelSchema(
			"position", Vans::VansTimelineValueType::Vec3, true) }, false, false }), error) ||
		!extensions.Seal(error)) return false;
	Vans::VansTimelineAsset asset = MakeProbeAsset("Test.CameraContinuous");
	Vans::VansTimelineCompileOptions options;
	options.extensions = &extensions;
	const auto compiled = Vans::VansTimelineCompiler::Compile(asset, options);
	if (!ExpectTimeline(static_cast<bool>(compiled),
		"stationary continuous Timeline failed compilation")) return false;
	auto applier = std::make_shared<ProbeSampleApplier>();
	applier->m_Type = Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(
		"Test.CameraContinuous.Output");
	Vans::VansTimelineApplierRegistry appliers;
	if (!appliers.Register(applier, error) || !appliers.Seal(false, error)) return false;
	Vans::VansTimelineSessionService sessions(*TimelineCatalog().clocks, appliers);
	Vans::VansTimelineSessionDesc desc;
	desc.timeline = compiled.timeline;
	desc.clockType = std::string(Vans::TimelineClockNames::Manual);
	desc.runtimeBindings = { { Vans::VansMakeStableId<Vans::VansTimelineBindingTag>("probe-binding"),
		{}, { 0, 1 }, 1 } };
	const auto created = sessions.Create(desc);
	if (!created || !sessions.Play(created.handle)) return false;
	const auto evaluateFrame = [&](Vans::VansTimelineSessionHandle handle)
	{
		sessions.Evaluate(handle, Vans::VansTimelineEvaluationPhase::PostScript);
		sessions.Evaluate(handle, Vans::VansTimelineEvaluationPhase::Camera);
	};
	sessions.Advance(created.handle, 1.0 / 60000.0);
	evaluateFrame(created.handle);
	sessions.Advance(created.handle, 0.0);
	evaluateFrame(created.handle);
	if (!sessions.Pause(created.handle)) return false;
	sessions.Advance(created.handle, 1.0);
	evaluateFrame(created.handle);
	if (!ExpectTimeline(applier->applyCount == 3 && applier->restoreCount == 0,
		"continuous Camera output was not resubmitted on zero-delta and paused frames")) return false;
	if (!ExpectTimeline(sessions.Release(created.handle) && applier->restoreCount == 1 && applier->value == 0.0,
		"stationary continuous output did not restore on Session release")) return false;

	desc.kind = Vans::VansTimelineSessionKind::Preview;
	const auto preview = sessions.Create(desc);
	const auto seek = [&](Vans::VansTimelineTick tick)
	{
		return sessions.Seek(preview.handle, tick, Vans::VansTimelineSeekPolicy::ContinuousOnly);
	};
	const auto query = [&] { return sessions.Query(preview.handle).value(); };
	if (!ExpectTimeline(preview && seek(200) && query().state == Vans::VansTimelinePlayerState::Paused,
		"Seeking a stopped preview did not hold the selected frame")) return false;
	evaluateFrame(preview.handle);
	sessions.Advance(preview.handle, 1.0);
	evaluateFrame(preview.handle);
	if (!ExpectTimeline(applier->applyCount == 5 && query().tick == 200 && applier->restoreCount == 1,
		"Preview stopped submitting its Camera output after a stationary seek")) return false;
	if (!sessions.Play(preview.handle) || !seek(500)) return false;
	sessions.Advance(preview.handle, 0.001);
	if (!ExpectTimeline(query().tick == 500, "Playback advanced before evaluating the ruler seek")) return false;
	evaluateFrame(preview.handle);
	sessions.Advance(preview.handle, 0.001);
	if (!ExpectTimeline(query().tick > 500, "Playback did not resume after the ruler frame")) return false;
	evaluateFrame(preview.handle);
	sessions.Advance(preview.handle, 1.0);
	evaluateFrame(preview.handle);
	if (!ExpectTimeline(query().state == Vans::VansTimelinePlayerState::Completed && query().tick == 1000 &&
		applier->restoreCount == 2 && seek(400) && query().state == Vans::VansTimelinePlayerState::Paused,
		"Completed preview did not restore before a new seek")) return false;
	evaluateFrame(preview.handle);
	if (!ExpectTimeline(sessions.Release(preview.handle) && applier->restoreCount == 3 && applier->value == 0.0,
		"Preview Stop did not restore the selected Camera output")) return false;
	std::cout << "TIMELINE_PREVIEW_CAMERA_HOLD_PASS phases=2 seek=stopped+playing+completed restore=end+stop\n";
	return true;
}

bool TestTimelineEventContract()
{
	auto payloads = std::make_shared<Vans::VansTimelinePayloadSchemaRegistry>();
	Vans::VansTimelinePayloadSchema schema;
	schema.stableName = "Test.TimelinePayload";
	schema.typeId = Vans::VansMakeStableId<Vans::VansTimelinePayloadTypeTag>(schema.stableName);
	Vans::VansTimelinePayloadFieldSchema field;
	field.name = "value";
	field.id = Vans::VansMakeStableId<Vans::VansTimelineFieldTag>(field.name);
	field.type = Vans::VansTimelineValueType::Int64;
	field.required = true;
	schema.fields.push_back(field);
	std::string error;
	if (!payloads->Register(std::move(schema), error) || !payloads->Seal(false, error)) return false;
	Vans::VansTimelineRuntimeSystem payloadRuntime(*TimelineCatalog().clocks);
	if (!payloadRuntime.SetPayloadSchemaRegistry(payloads, error)) return false;

	Vans::VansTimelineAsset asset;
	asset.durationTicks = 100;
	asset.playbackRange = { 0, 100 };
	asset.workRange = asset.playbackRange;
	asset.markers.push_back({ "marker", 5, "Marker", {}, "Test", true, true, true,
		"EveryCrossing", Vans::VansMakeStableId<Vans::VansTimelinePayloadTypeTag>("Test.TimelinePayload"),
		Vans::VansSerializedValue::Object({ { "value", Vans::VansSerializedValue::Int(5) } }) });
	asset.markers.push_back({ "origin-marker", 0, "Origin", {}, "Test", true, true, true,
		"EveryCrossing", Vans::VansMakeStableId<Vans::VansTimelinePayloadTypeTag>("Test.TimelinePayload"),
		Vans::VansSerializedValue::Object({ { "value", Vans::VansSerializedValue::Int(0) } }) });
	Vans::VansTimelineTrack track;
	track.id = "signal-track";
	track.type = Vans::VansTimelineTrackTypeRef::FromName(std::string(Vans::TimelineNames::EventSignal));
	track.extensionData = Vans::VansSerializedValue::Object({
		{ "signalId", Vans::VansSerializedValue::String("signal") },
		{ "payloadType", Vans::VansSerializedValue::String("Test.TimelinePayload") },
		{ "payload", Vans::VansSerializedValue::Object({ { "value", Vans::VansSerializedValue::Int(7) } }) },
		{ "lane", Vans::VansSerializedValue::String("GameLogic") },
		{ "dispatchTiming", Vans::VansSerializedValue::String("NextFrame") },
		{ "firePolicy", Vans::VansSerializedValue::String("EveryCrossing") },
		{ "editorSafe", Vans::VansSerializedValue::Bool(true) } });
	Vans::VansTimelineSection section;
	section.id = "signal-section";
	section.startTick = 10;
	section.durationTicks = 1;
	section.sourceOutTick = 1;
	track.sections.push_back(std::move(section));
	Vans::VansTimelineSection originSection;
	originSection.id = "origin-signal-section";
	originSection.durationTicks = 1;
	originSection.sourceOutTick = 1;
	track.sections.push_back(std::move(originSection));
	asset.tracks.push_back(std::move(track));
	Vans::VansTimelineCompileOptions options;
	options.extensions = TimelineCatalog().trackExtensions;
	options.validation.hasPayloadSchema = [&](Vans::VansTimelinePayloadTypeId id)
	{ return payloadRuntime.HasPayloadSchema(id); };
	options.validation.validatePayload = [&](Vans::VansTimelinePayloadTypeId id,
		const Vans::VansSerializedValue& payload, std::string& payloadError)
	{ return payloadRuntime.ValidatePayload(id, payload, payloadError); };
	Vans::VansEventLane resolvedLane = Vans::VansEventLane::Editor;
	const std::vector<std::string> expectedSignalLanes = {
		"GameLogic", "Script", "MainThread", "Diagnostics", "RenderPrep"
	};
	if (!ExpectTimeline(Vans::VansTimelineSignalLaneNames() == expectedSignalLanes &&
		Vans::VansResolveTimelineSignalLane("GameLogic", resolvedLane) &&
		resolvedLane == Vans::VansEventLane::GameLogic &&
		!Vans::VansResolveTimelineSignalLane("Editor", resolvedLane),
		"Timeline signal lane catalog exposes an unavailable runtime lane")) return false;
	Vans::VansTimelineAsset editorLaneAsset = asset;
	for (auto& [name, value] : editorLaneAsset.tracks.front().extensionData.objectFields)
		if (name == "lane") value = Vans::VansSerializedValue::String("Editor");
	const auto editorLaneCompile = Vans::VansTimelineCompiler::Compile(editorLaneAsset, options);
	const bool rejectedEditorLane = std::any_of(
		editorLaneCompile.diagnostics.begin(), editorLaneCompile.diagnostics.end(),
		[](const Vans::VansTimelineDiagnostic& diagnostic)
		{
			return diagnostic.code == "Timeline.SourceEnumValueInvalid" &&
				diagnostic.propertyPath == "lane";
		});
	if (!ExpectTimeline(!editorLaneCompile && rejectedEditorLane,
		"Timeline compiler accepted the editor-only Signal lane")) return false;
	const auto compiled = Vans::VansTimelineCompiler::Compile(asset, options);
	if (!ExpectTimeline(static_cast<bool>(compiled), "event Timeline failed compilation")) return false;
	Vans::VansTimelineApplierRegistry appliers;
	if (!appliers.Seal(true, error)) return false;
	Vans::VansTimelineSessionService sessions(
		*TimelineCatalog().clocks, appliers, payloads.get());
	Vans::VansTimelineSessionDesc desc;
	desc.timeline = compiled.timeline;
	desc.clockType = std::string(Vans::TimelineClockNames::Manual);
	const auto created = sessions.Create(desc);
	if (!created || !sessions.Play(created.handle)) return false;
	int markers = 0;
	int signals = 0;
	std::vector<Vans::VansTimelineEventContext> eventContexts;
	auto markerConnection = Vans::VansEventBus::Get().Subscribe<Vans::VansTimelineMarkerReachedEvent>(
		[&](const auto& event) { ++markers; eventContexts.push_back(event.context); },
		Vans::VansEventLane::GameLogic);
	auto signalConnection = Vans::VansEventBus::Get().Subscribe<Vans::VansTimelineSignalFiredEvent>(
		[&](const auto& event) { ++signals; eventContexts.push_back(event.context); },
		Vans::VansEventLane::GameLogic);
	sessions.Advance(created.handle, 12.0 / 60000.0);
	sessions.Evaluate(created.handle, Vans::VansTimelineEvaluationPhase::PostScript);
	Vans::VansEventBus::Get().Flush(Vans::VansEventLane::GameLogic);
	if (!ExpectTimeline(markers == 2 && signals == 0,
		"Timeline SameFrame marker or NextFrame signal timing is wrong")) return false;
	Vans::VansEventBus::Get().BeginFrame();
	Vans::VansEventBus::Get().Flush(Vans::VansEventLane::GameLogic);
	if (!ExpectTimeline(signals == 2, "Timeline NextFrame signals were not delivered")) return false;
	std::unordered_set<std::uint64_t> sequences;
	for (const auto& context : eventContexts)
		if (!ExpectTimeline(context.session == created.handle && context.root == created.handle &&
			context.correlation != 0 && sequences.insert(context.sequence).second,
			"typed Timeline event lost session/root/correlation or unique sequence")) return false;
	return sessions.Release(created.handle);
}

bool TestTimelineSubTimelineContract()
{
	Vans::VansTimelineAsset child = MakeProbeAsset();
	child.durationTicks = 50;
	child.playbackRange = { 0, 50 };
	child.workRange = child.playbackRange;
	child.tracks.front().sections.front().durationTicks = 50;
	child.tracks.front().sections.front().sourceOutTick = 50;
	Vans::VansTimelineParameterDescriptor inheritedParameter;
	inheritedParameter.id = Vans::VansMakeStableId<Vans::VansTimelineParameterTag>("Test.Inherited");
	inheritedParameter.name = "Inherited";
	inheritedParameter.type = Vans::VansTimelineValueType::Float;
	inheritedParameter.defaultValue = 1.0f;
	child.parameters.push_back(inheritedParameter);
	child.tracks.front().condition.parameterId = inheritedParameter.id;
	child.tracks.front().condition.expectedValue = 4.0f;
	Vans::VansTimelineTrack cameraTrack;
	cameraTrack.id = "nested-camera-track";
	cameraTrack.type = Vans::VansTimelineTrackTypeRef::FromName(std::string(Vans::TimelineNames::CameraProperty));
	cameraTrack.bindingId = "probe-binding";
	Vans::VansTimelineSection cameraSection;
	cameraSection.id = "nested-camera-section";
	cameraSection.durationTicks = 50;
	cameraSection.sourceOutTick = 50;
	cameraTrack.sections.push_back(std::move(cameraSection));
	child.tracks.push_back(std::move(cameraTrack));
	Vans::VansTimelinePayloadSchema payloadSchema;
	payloadSchema.stableName = "Test.NestedPreview";
	const auto payloadType = Vans::VansMakeStableId<Vans::VansTimelinePayloadTypeTag>(payloadSchema.stableName);
	for (const bool editorSafe : { true, false })
	{
		const std::string id = editorSafe ? "safe" : "unsafe";
		child.markers.push_back({ id + "-marker", editorSafe ? 12 : 13, id, {}, {}, false, true,
			editorSafe, "EveryCrossing", payloadType, Vans::VansSerializedValue::Object({}) });
		Vans::VansTimelineTrack signalTrack;
		signalTrack.id = id + "-signal-track";
		signalTrack.type = Vans::VansTimelineTrackTypeRef::FromName(std::string(Vans::TimelineNames::EventSignal));
		signalTrack.extensionData = Vans::VansSerializedValue::Object({
			{ "signalId", Vans::VansSerializedValue::String(id + "-signal") },
			{ "payloadType", Vans::VansSerializedValue::String(payloadSchema.stableName) },
			{ "payload", Vans::VansSerializedValue::Object({}) },
			{ "firePolicy", Vans::VansSerializedValue::String("EveryCrossing") },
			{ "editorSafe", Vans::VansSerializedValue::Bool(editorSafe) } });
		Vans::VansTimelineSection signalSection;
		signalSection.id = id + "-signal-section";
		signalSection.startTick = editorSafe ? 12 : 13;
		signalTrack.sections.push_back(std::move(signalSection));
		child.tracks.push_back(std::move(signalTrack));
	}
	Vans::VansTimelineAsset root;
	root.durationTicks = 100;
	root.playbackRange = { 0, 100 };
	root.workRange = root.playbackRange;
	root.parameters.push_back(inheritedParameter);
	Vans::VansTimelineTrack track;
	track.id = "child-track";
	track.type = Vans::VansTimelineTrackTypeRef::FromName(std::string(Vans::TimelineNames::SubTimeline));
	track.extensionData = Vans::VansSerializedValue::Object({
		{ "failurePolicy", Vans::VansSerializedValue::String("FailParent") } });
	Vans::VansTimelineSection section;
	section.id = "child-section";
	section.durationTicks = 50;
	section.sourceOutTick = 50;
	section.assetGuid = "child-guid";
	track.sections.push_back(std::move(section));
	root.tracks.push_back(std::move(track));
	Vans::VansTimelineCompileOptions options;
	options.extensions = TimelineCatalog().trackExtensions;
	options.dependencyLoader = [&](const Vans::VansTimelineDependency&, Vans::VansTimelineAsset& loaded,
		std::string& identity, std::string&) { loaded = child; identity = "child-guid"; return true; };
	const auto compiled = Vans::VansTimelineCompiler::Compile(root, options);
	if (!ExpectTimeline(static_cast<bool>(compiled) && compiled.timeline->ChildTimelines().size() == 1,
		"SubTimeline was not compiled into the root asset")) return false;
	auto applier = std::make_shared<ProbeSampleApplier>();
	applier->m_Type = Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(
		std::string(Vans::TimelineNames::Transform) + ".Output");
	auto camera = std::make_shared<ProbeSampleApplier>();
	camera->m_Type = Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(
		std::string(Vans::TimelineNames::CameraProperty) + ".Output");
	Vans::VansTimelineApplierRegistry appliers;
	Vans::VansTimelinePayloadSchemaRegistry payloads;
	std::string error;
	if (!payloads.Register(std::move(payloadSchema), error) || !payloads.Seal(false, error) ||
		!appliers.Register(applier, error) || !appliers.Register(camera, error) || !appliers.Seal(false, error))
		return false;
	Vans::VansTimelineSessionService sessions(*TimelineCatalog().clocks, appliers, &payloads);
	Vans::VansTimelineSessionDesc desc;
	desc.timeline = compiled.timeline;
	desc.clockType = std::string(Vans::TimelineClockNames::Manual);
	const Vans::VansGenerationHandle injectedTarget{ 17, 6 };
	desc.runtimeBindings.push_back({
		Vans::VansMakeStableId<Vans::VansTimelineBindingTag>("probe-binding"),
		Vans::VansMakeStableId<Vans::VansRuntimeObjectTypeTag>("Test.NestedTarget"),
		injectedTarget, 1 });
	desc.parameterOverrides.push_back({ inheritedParameter.id, 4.0f });
	const auto created = sessions.Create(desc);
	if (!created || !sessions.Play(created.handle)) return false;
	sessions.Advance(created.handle, 10.0 / 60000.0);
	sessions.Evaluate(created.handle, Vans::VansTimelineEvaluationPhase::PostScript);
	if (!ExpectTimeline(applier->applyCount == 1 && !applier->lastEditorPreview &&
		applier->lastTarget == injectedTarget,
		"SubTimeline did not inherit and apply its runtime binding")) return false;
	if (!sessions.Release(created.handle)) return false;
	if (!ExpectTimeline(!sessions.Query(created.handle) && applier->restoreCount == 1 &&
		applier->value == 0.0,
		"root release did not propagate to child Session")) return false;

	applier->failApply = true;
	const auto failingRoot = sessions.Create(desc);
	if (!failingRoot || !sessions.Play(failingRoot.handle)) return false;
	sessions.Advance(failingRoot.handle, 10.0 / 60000.0);
	sessions.Evaluate(failingRoot.handle, Vans::VansTimelineEvaluationPhase::PostScript);
	const auto failed = sessions.Query(failingRoot.handle);
	if (!ExpectTimeline(failed && failed->state == Vans::VansTimelinePlayerState::Error,
		"SubTimeline apply failure did not propagate to the parent Session")) return false;
	if (!sessions.Release(failingRoot.handle)) return false;
	applier->failApply = false;

	desc.kind = Vans::VansTimelineSessionKind::Preview;
	const auto preview = sessions.Create(desc);
	if (!preview) return false;
	std::vector<std::string> markers;
	std::vector<std::string> signals;
	auto markerConnection = Vans::VansEventBus::Get().Subscribe<Vans::VansTimelineMarkerReachedEvent>(
		[&](const auto& event) { if (event.context.root == preview.handle) markers.push_back(event.markerId); },
		Vans::VansEventLane::GameLogic);
	auto signalConnection = Vans::VansEventBus::Get().Subscribe<Vans::VansTimelineSignalFiredEvent>(
		[&](const auto& event) { if (event.context.root == preview.handle) signals.push_back(event.signalId); },
		Vans::VansEventLane::GameLogic);
	const auto evaluate = [&]
	{
		sessions.Evaluate(preview.handle, Vans::VansTimelineEvaluationPhase::PostScript);
		sessions.Evaluate(preview.handle, Vans::VansTimelineEvaluationPhase::Camera);
		Vans::VansEventBus::Get().Flush(Vans::VansEventLane::GameLogic);
	};
	using SeekPolicy = Vans::VansTimelineSeekPolicy;
	const auto seek = [&](Vans::VansTimelineTick tick, SeekPolicy policy)
	{
		if (!sessions.Seek(preview.handle, tick, policy)) return false;
		evaluate();
		return true;
	};
	if (!seek(20, SeekPolicy::SafeEdges)) return false;
	const auto initialCameraFrames = camera->applyCount;
	evaluate();
	if (!ExpectTimeline(camera->lastEditorPreview && applier->lastEditorPreview && camera->value == 1.0 &&
		camera->applyCount == initialCameraFrames + 1 && markers.empty() && signals.empty(),
		"A paused SubTimeline lost its Camera frame or bypassed preview event restrictions")) return false;
	if (!ExpectTimeline(sessions.SetPreviewOptions(preview.handle, true, true) &&
		seek(0, SeekPolicy::ContinuousOnly) && seek(20, SeekPolicy::ContinuousOnly) &&
		markers.empty() && signals.empty(),
		"Continuous-only preview seeking published child edges")) return false;
	if (!ExpectTimeline(seek(0, SeekPolicy::ContinuousOnly) && seek(20, SeekPolicy::SafeEdges) &&
		markers == std::vector<std::string>{ "safe-marker" } && signals == std::vector<std::string>{ "safe-signal" },
		"Safe Events did not limit child markers and signals to editor-safe crossings")) return false;
	if (!ExpectTimeline(sessions.SetPreviewOptions(preview.handle, false, true) &&
		seek(0, SeekPolicy::ContinuousOnly) && seek(20, SeekPolicy::SafeEdges) &&
		markers.size() == 1 && signals.size() == 1,
		"Disabling Safe Events did not reach the existing child Session")) return false;

	const auto restoreCount = camera->restoreCount;
	if (!sessions.SetPreviewOptions(preview.handle, true, false)) return false;
	evaluate();
	if (!ExpectTimeline(camera->restoreCount == restoreCount + 1 && camera->value == 0.0 &&
		sessions.Query(preview.handle)->tick == 20, "Disabling SubTimelines did not restore its camera in place")) return false;
	if (!sessions.SetPreviewOptions(preview.handle, true, true)) return false;
	evaluate();
	if (!ExpectTimeline(camera->value == 1.0 && sessions.Query(preview.handle)->tick == 20 &&
		markers.size() == 1 && signals.size() == 1, "Re-enabling SubTimelines replayed old edges or lost the current frame"))
		return false;
	if (!ExpectTimeline(sessions.Release(preview.handle) && camera->restoreCount == restoreCount + 2 &&
		camera->value == 0.0, "Closing nested preview did not restore its Camera output")) return false;
	std::cout << "TIMELINE_NESTED_PREVIEW_PASS camera=held+restored markers=safe-only signals=safe-only options=live\n";
	return true;
}

bool TestTimelinePreAnimatedStackContract()
{
	// 完整的堆栈顺序由 Session/Writer 合约覆盖；这里验证空恢复和重复释放保持幂等。
	Vans::VansTimelinePreAnimatedState state;
	Vans::VansTimelineApplierRegistry registry;
	auto applier = std::make_shared<ProbeSampleApplier>();
	applier->m_Type = Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>("Test.StackOutput");
	std::string error;
	if (!registry.Register(applier, error) || !registry.Seal(false, error)) return false;
	state.BindAppliers(&registry);
	const Vans::VansTimelineWriterHandle lower{ 0, 1 };
	const Vans::VansTimelineWriterHandle upper{ 1, 1 };
	const Vans::VansTimelineResourceId resource{ Vans::VansStableHash64("Test.Resource"), 1 };
	auto lowerToken = applier->Capture(lower, 1.0, resource);
	auto upperToken = applier->Capture(upper, 2.0, resource);
	lowerToken.applier = 0;
	upperToken.applier = 0;
	const Vans::VansTimelinePreAnimatedStoreResult lowerStore = state.Store(lowerToken);
	const Vans::VansTimelinePreAnimatedStoreResult upperStore = state.Store(upperToken);
	const Vans::VansTimelinePreAnimatedStoreResult repeatedUpperStore = state.Store(upperToken);
	if (!ExpectTimeline(lowerStore.accepted && !lowerStore.overlappingWriter.IsValid() &&
		upperStore.accepted && upperStore.overlappingWriter == lower &&
		repeatedUpperStore.accepted && !repeatedUpperStore.overlappingWriter.IsValid(),
		"same-resource writer overlap was not reported exactly once")) return false;
	if (!ExpectTimeline(!state.ReleaseWriter(lower, true) && applier->value == 2.0 &&
		applier->restoreCount == 0 && applier->deactivateCount == 1,
		"lower writer restored through an active upper writer")) return false;
	if (!ExpectTimeline(state.ReleaseWriter(upper, true) && applier->value == 0.0 &&
		applier->restoreCount == 2 && applier->deactivateCount == 2,
		"deferred writer restores did not unwind in reverse order")) return false;
	state.RestoreAll();
	if (!ExpectTimeline(applier->value == 0.0 && applier->restoreCount == 2 &&
		applier->deactivateCount == 2, "pre-animated state is not idempotent")) return false;

	Vans::VansTimelineAsset asset = MakeProbeAsset();
	Vans::VansTimelineTrack overlappingTrack = asset.tracks.front();
	overlappingTrack.id = "overlapping-probe-track";
	overlappingTrack.sections.front().id = "overlapping-probe-section";
	overlappingTrack.sections.front().channels.front().id = "overlapping-probe-channel";
	overlappingTrack.sections.front().channels.front().keys.front().id = "overlapping-probe-key";
	asset.tracks.push_back(std::move(overlappingTrack));
	Vans::VansTimelineCompileOptions options;
	options.extensions = TimelineCatalog().trackExtensions;
	const auto compiled = Vans::VansTimelineCompiler::Compile(asset, options);
	if (!ExpectTimeline(static_cast<bool>(compiled),
		"same-resource overlap Timeline failed compilation")) return false;
	auto overlapApplier = std::make_shared<ProbeSampleApplier>();
	overlapApplier->m_Type = Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(
		std::string(Vans::TimelineNames::Transform) + ".Output");
	overlapApplier->resource = resource;
	Vans::VansTimelineApplierRegistry overlapAppliers;
	if (!overlapAppliers.Register(overlapApplier, error) || !overlapAppliers.Seal(false, error)) return false;
	Vans::VansTimelineSessionService sessions(
		*TimelineCatalog().clocks, overlapAppliers);
	Vans::VansTimelineSessionDesc desc;
	desc.timeline = compiled.timeline;
	desc.clockType = std::string(Vans::TimelineClockNames::Manual);
	desc.runtimeBindings = { { Vans::VansMakeStableId<Vans::VansTimelineBindingTag>("probe-binding"),
		{}, { 0, 1 }, 1 } };
	const auto created = sessions.Create(desc);
	if (!created || !sessions.Play(created.handle)) return false;
	sessions.Advance(created.handle, 1.0 / 60000.0);
	sessions.Evaluate(created.handle, Vans::VansTimelineEvaluationPhase::PostScript);
	sessions.Advance(created.handle, 1.0 / 60000.0);
	sessions.Evaluate(created.handle, Vans::VansTimelineEvaluationPhase::PostScript);
	const std::size_t overlapDiagnostics = std::count_if(
		sessions.Diagnostics().begin(), sessions.Diagnostics().end(),
		[](const Vans::VansTimelineDiagnostic& diagnostic)
		{ return diagnostic.code == "Timeline.ResourceWriterOverlap"; });
	if (!ExpectTimeline(overlapDiagnostics == 1 && sessions.Query(created.handle) &&
		sessions.Query(created.handle)->state == Vans::VansTimelinePlayerState::Playing,
		"same-resource overlap diagnostic repeated or failed its Session")) return false;
	if (!sessions.Release(created.handle)) return false;
	return ExpectTimeline(overlapApplier->restoreCount == 2 && overlapApplier->value == 0.0,
		"same-resource overlap release leaked a writer or restore token");
}

bool TestTimelineTimeContract()
{
	const Vans::VansTimelineTimebase ntsc{ 60000, 30000, 1001 };
	const auto oneMinute = Vans::VansTimelineTime::FrameToTick(1798, ntsc);
	if (!ExpectTimeline(Vans::VansTimelineTime::FormatTimecode(oneMinute, ntsc, true) == "00:00:59;28",
		"drop-frame timecode changed")) return false;
	const auto pingPong = Vans::VansTimelineSectionTimeMapper::Map(
		150, 0, 400, 10, 110, 1.0, false, Vans::VansTimelineLoopMode::PingPong, 4, 0.0);
	return ExpectTimeline(pingPong.active && pingPong.localTick == 59 && pingPong.reversed,
		"ping-pong section mapping changed");
}
