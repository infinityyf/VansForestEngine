#include "VansLocalAnimator.h"

#include "VansAnimationController.h"
#include "VansPoseMath.h"
#include "../Util/VansLog.h"

#include <cmath>
#include <algorithm>
#include <unordered_set>

namespace VansGraphics
{
	struct VansLocalAnimatorSet::Instance
	{
		VansLocalAnimatorDefinition definition;
		std::unique_ptr<VansAnimationController> controller;
		VansCompiledBoneMask mask;
	};

	VansLocalAnimatorSet::VansLocalAnimatorSet() = default;
	VansLocalAnimatorSet::~VansLocalAnimatorSet() = default;

	bool VansLocalAnimatorSet::ValidateDefinitions(const std::vector<VansLocalAnimatorDefinition>& definitions, std::string& error)
	{
		std::unordered_set<std::string> ids;
		for (const auto& definition : definitions)
			if (definition.id.empty() || !ids.insert(definition.id).second ||
				!std::isfinite(definition.weight) || definition.weight < 0 || definition.weight > 1)
			{
				error = "Local Animator requires unique nonempty ids and weights in [0, 1]";
				return false;
			}
		return true;
	}

	bool VansLocalAnimatorSet::Configure(std::vector<VansLocalAnimatorSetup> setups,
		const Skeleton& skeleton, std::string& error)
	{
		error.clear();
		std::vector<VansLocalAnimatorDefinition> definitions;
		for (const auto& setup : setups) definitions.push_back(setup.definition);
		if (!ValidateDefinitions(definitions, error)) return false;
		std::vector<std::unique_ptr<Instance>> instances;
		for (auto& setup : setups)
		{
			const auto& definition = setup.definition;
			if (!setup.controller || !setup.controller->IsLocalPoseOnly() ||
				!setup.controller->GetRuntimeSkeleton() ||
				!skeleton.MatchesAnimationLayout(*setup.controller->GetRuntimeSkeleton()))
			{
				error = "Local Animator '" + definition.id + "' requires the host skeleton and LocalPose compilation";
				return false;
			}
			if (definition.maskGuid.empty())
			{
				error = "Local Animator '" + definition.id + "' requires an explicit Bone Mask";
				return false;
			}
			auto mask = VansBoneMaskCompiler::Compile(setup.mask, skeleton);
			bool writesRoot = false;
			for (std::uint32_t bone : mask.activeBones)
				writesRoot |= skeleton.bones[bone].parentIndex < 0;
			if (!mask.valid || mask.allZero || writesRoot)
			{
				error = "Local Animator '" + definition.id + "' requires a nonempty valid mask excluding skeleton roots";
				return false;
			}
			auto instance = std::make_unique<Instance>();
			instance->definition = definition;
			instance->controller = std::move(setup.controller);
			instance->mask = std::move(mask);
			if (definition.autoPlay) instance->controller->Play();
			if (const auto* previous = Find(definition.id))
			{
				std::string diagnostic;
				if (!instance->controller->TransferRuntimeStateFrom(*previous, skeleton, diagnostic))
					VANS_LOG_WARN("[LocalAnimator] " << definition.id << ": " << diagnostic);
			}
			instances.push_back(std::move(instance));
		}
		const bool sameIds = instances.size() == m_Instances.size() &&
			std::all_of(instances.begin(), instances.end(), [&](const auto& instance) { return Find(instance->definition.id) != nullptr; });
		m_Instances = std::move(instances);
		m_BindPose.clear();
		if (!m_Instances.empty()) VansAnimationLayerMixer::BuildBindPose(skeleton, m_BindPose);
		if (!sameIds && ++m_Generation == 0) ++m_Generation;
		return true;
	}

	bool VansLocalAnimatorSet::MatchesSkeleton(const Skeleton& skeleton) const
	{
		return m_Instances.empty() || m_Instances.front()->mask.skeletonSignature == skeleton.signature;
	}

	VansAnimationController* VansLocalAnimatorSet::Find(const std::string& id) const
	{
		for (const auto& instance : m_Instances)
			if (instance->definition.id == id) return instance->controller.get();
		return nullptr;
	}

	std::vector<VansLocalAnimatorDefinition> VansLocalAnimatorSet::GetDefinitions() const
	{
		std::vector<VansLocalAnimatorDefinition> definitions;
		for (const auto& instance : m_Instances) definitions.push_back(instance->definition);
		return definitions;
	}

	bool VansLocalAnimatorSet::SetWeight(const std::string& id, float weight)
	{
		if (!std::isfinite(weight) || weight < 0 || weight > 1) return false;
		for (auto& instance : m_Instances)
			if (instance->definition.id == id) { instance->definition.weight = weight; return true; }
		return false;
	}

	bool VansLocalAnimatorSet::SetEnabled(const std::string& id, bool enabled)
	{
		for (auto& instance : m_Instances)
			if (instance->definition.id == id) { instance->definition.enabled = enabled; return true; }
		return false;
	}

	void VansLocalAnimatorSet::Advance(float deltaTime, const Skeleton& skeleton)
	{
		if (m_HostPaused) return;
		for (auto& instance : m_Instances)
			if (instance->definition.enabled) instance->controller->Update(deltaTime, skeleton);
	}

	bool VansLocalAnimatorSet::Apply(std::vector<glm::mat4>& localTransforms,
		const Skeleton& skeleton, std::string& error) const
	{
		VansPosePayload base;
		for (const auto& instance : m_Instances)
		{
			const auto& source = instance->controller->GetLocalPoseOutput();
			if (!instance->definition.enabled || instance->definition.weight == 0 || !source.valid)
				continue;
			if (!base.valid)
			{
				if (!VansPoseMath::FromMatrices(localTransforms, base.localPose))
				{ error = "Local Animator host pose cannot be decomposed"; return false; }
				base.valid = true;
			}
			VansAnimationLayerDefinition layer;
			layer.curves = VansLayerCurveMode::BaseOnly;
			layer.events = VansLayerEventMode::Ignore;
			base = VansAnimationLayerMixer::ApplyLayer(std::move(base), source, layer,
				instance->mask, skeleton, m_BindPose, instance->definition.weight);
			// 不重组遮罩外矩阵，确保身体姿态逐元素保持原值。
			for (std::uint32_t bone : instance->mask.activeBones)
				localTransforms[bone] = VansPoseMath::Compose(base.localPose[bone]);
		}
		return true;
	}

	void VansLocalAnimatorSet::StartAutoplay()
	{
		m_HostPaused = false;
		for (auto& instance : m_Instances)
			if (instance->definition.autoPlay && instance->controller->GetPlaybackState() == AnimationState::Stopped)
				instance->controller->Play();
	}
	void VansLocalAnimatorSet::Stop()
	{
		m_HostPaused = false;
		for (auto& instance : m_Instances) instance->controller->Stop();
	}
}
