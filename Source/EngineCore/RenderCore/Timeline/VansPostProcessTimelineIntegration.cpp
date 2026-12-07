#include "VansPostProcessTimelineIntegration.h"

#include "../../PostProcessCore/VansPostProcessProfile.h"
#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../TimelineRuntime/VansTimelineEvaluator.h"
#include "../../TimelineRuntime/VansTimelineModuleApplierState.h"
#include "../../TimelineRuntime/VansTimelineSampleExtension.h"

#include <algorithm>

namespace VansGraphics
{
namespace
{
float Number(const Vans::VansTimelineValue& value, float fallback)
{
	if (const auto* number = std::get_if<float>(&value)) return *number;
	if (const auto* number = std::get_if<double>(&value)) return static_cast<float>(*number);
	if (const auto* number = std::get_if<std::int32_t>(&value)) return static_cast<float>(*number);
	if (const auto* number = std::get_if<std::int64_t>(&value)) return static_cast<float>(*number);
	return fallback;
}

struct PostProcessRestoreState
{
	Vans::VansTimelineWriterHandle writer;
	VansPostProcessProfile previous;
};

class FadeTimelineApplier final : public Vans::IVansTimelineOutputApplier
{
public:
	FadeTimelineApplier(
		VansPostProcessProfile& profile,
		const Vans::VansAssetObjectRepository& repository)
		: m_Profile(profile), m_Repository(repository) {}
	Vans::VansTimelineOutputTypeId OutputType() const override
	{
		return Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(
			std::string(Vans::TimelineNames::FadePostProcess) + ".Output");
	}
	std::string_view StableName() const override { return "Render.FadePostProcessTimelineApplier"; }
	std::uint32_t PayloadSize() const override { return sizeof(Vans::VansTimelineSampleOutput); }
	std::uint32_t PayloadAlignment() const override { return alignof(Vans::VansTimelineSampleOutput); }
	Vans::VansTimelineApplyResult Apply(const Vans::VansTimelineApplyContext& context,
		const Vans::VansResolvedTimelineTarget&, Vans::VansTimelineOutputPayloadView view) override
	{
		const auto* sample = view.As<Vans::VansTimelineSampleOutput>();
		if (!sample || !sample->active || !context.section) return { Vans::VansTimelineApplyStatus::Ignored };
		const Vans::VansTimelineCompiledDataReader reader(
			context.timeline.CompiledBytes(), context.timeline.CompiledValues());
		const Vans::VansTimelineValue* modeValue = reader.ValueAt(context.section->extensionData, 0);
		const auto* mode = modeValue ? std::get_if<std::string>(modeValue) : nullptr;
		auto [restore, state] = m_State.Acquire(context.writer, [&]
		{
			return PostProcessRestoreState{ context.writer, m_Profile };
		});
		(void)state;
		float value = static_cast<float>(sample->weight);
		for (const Vans::VansTimelineChannel& channel : context.section->channels)
			if (channel.name == "weight")
				if (const auto sampled = Vans::VansTimelineEvaluator::SampleChannel(channel, sample->localTick))
					value *= Number(*sampled, 1.0f);
		value = std::clamp(value, 0.0f, 1.0f);
		if (!mode || *mode == "Fade")
		{
		if (const Vans::VansTimelineValue* colorValue = reader.ValueAt(context.section->extensionData, 1))
			if (const auto* color = std::get_if<Vans::VansTimelineColorLinear>(colorValue))
			{
				m_Profile.m_TimelineFadeColorR = static_cast<float>(color->value[0]);
				m_Profile.m_TimelineFadeColorG = static_cast<float>(color->value[1]);
				m_Profile.m_TimelineFadeColorB = static_cast<float>(color->value[2]);
			}
		m_Profile.m_TimelineFadeOpacity = value;
		}
		else
		{
			if (context.section->assetGuid.empty())
				return { Vans::VansTimelineApplyStatus::Failed, {}, "PostProcess mode requires a profile asset" };
			Vans::VansAssetGuid guid;
			if (!Vans::VansAssetGuid::TryParse(context.section->assetGuid, guid))
				return { Vans::VansTimelineApplyStatus::Failed, {}, "PostProcess profile GUID is invalid" };
			const std::shared_ptr<const VansPostProcessProfile> target =
				m_Repository.ResolveLatest<VansPostProcessProfile>(guid);
			if (!target)
				return { Vans::VansTimelineApplyStatus::Failed, {},
					"PostProcess profile memory snapshot is unavailable" };
			m_Profile = VansBlendPostProcessProfile(state->previous, *target, value);
		}
		const Vans::VansTimelineResourceId resource{ Vans::VansStableHash64("Render.PostProcess"),
			static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(&m_Profile)) };
		return { Vans::VansTimelineApplyStatus::Applied, { restore, {}, {}, resource } };
	}
	bool Restore(Vans::VansTimelineRestoreToken token) override
	{
		PostProcessRestoreState* state = m_State.Resolve(token.handle);
		if (!state) return false;
		m_Profile = state->previous;
		return m_State.Release(token.handle);
	}
	void ReleaseWriter(Vans::VansTimelineWriterHandle writer) override { m_State.ReleaseWriter(writer); }
	void ReleaseAll() override { m_State.Clear(); }
private:
	VansPostProcessProfile& m_Profile;
	const Vans::VansAssetObjectRepository& m_Repository;
	Vans::VansTimelineModuleApplierState<PostProcessRestoreState> m_State;
};
}

bool VansRegisterPostProcessTimelineExtensions(
	Vans::VansTimelineTrackExtensionRegistry& registry,
	std::string& error)
{
	using F = Vans::VansTimelineValueType;
	auto descriptor = Vans::VansMakeTimelineSampleExtension(
		Vans::TimelineNames::FadePostProcess, "Fade / Post Process", "Cinematic",
		Vans::VansTimelineEvaluationPhase::PostScript,
		Vans::VansTimelineBindingRequirement::None,
		Vans::VansTimelineContinuousTrackFlags(),
		{ { Vans::VansMakeTimelineSourceField("mode", F::Enum, std::string("Fade"), false,
				{ "Fade", "PostProcess" }),
			Vans::VansMakeTimelineSourceField(
				"color", F::ColorLinear, Vans::VansTimelineColorLinear{}) },
			{ Vans::VansMakeTimelineChannelSchema("weight", F::Float) }, false, false });
	descriptor.sectionAssetKind = "PostProcessProfile";
	return registry.Register(std::move(descriptor), error);
}

bool VansRegisterPostProcessTimelineIntegration(
	VansPostProcessProfile& profile,
	const Vans::VansAssetObjectRepository& repository,
	Vans::VansTimelineApplierRegistry& registry,
	std::string& error)
{
	return registry.Register(std::make_shared<FadeTimelineApplier>(profile, repository), error);
}
}
