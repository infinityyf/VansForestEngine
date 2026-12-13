#pragma once

#include "VansAnimationClip.h"
#include "VansAnimatorIO.h"

#include <functional>
#include <memory>
#include <optional>

namespace VansGraphics
{
	enum class VansAnimatorRuntimeCompileMode
	{
		FullGraph,
		RetargetSource,
		LocalPose,
		ExternalPoseTarget
	};

	struct VansAnimatorRuntimeCompileOptions
	{
		VansAnimatorRuntimeCompileMode mode = VansAnimatorRuntimeCompileMode::FullGraph;
		bool enableTargetPostProcess = true;
		bool enableFinalComposition = true;
		bool enableRootMotion = false;
		bool extractGraphRootMotion = true;
		// Explicit Scene setting overrides the Animator's authored root frame.
		std::optional<bool> normalizeRootPose;
		bool enableDebugMetrics = false;
		// Scene retarget targets may explicitly select a target-skeleton Rig while
		// the Animator keeps its default Rig for direct/source evaluation.
		std::string animationRigGuidOverride;
		std::function<std::shared_ptr<const VansAnimationRigAsset>(
			const std::string&, std::string&)> rigResolver;
		VansGroundQueryProfileResolver queryProfileResolver;
	};

	using VansAnimatorClipResolver = std::function<bool(
		const AnimatorClipRef&,
		std::shared_ptr<const VansAnimationClipAsset>&,
		std::string&)>;
	using VansAnimatorMaskResolver = std::function<bool(
		const VansAnimationLayerDefinition&,
		std::shared_ptr<const VansBoneMaskAsset>&,
		std::string&)>;

	// The single Definition -> runtime Instance boundary shared by Scene build,
	// Retarget sources and isolated editor preview sessions.
	class VansAnimatorRuntimeCompiler
	{
	public:
		static std::unique_ptr<VansAnimationController> Compile(
			const AnimatorAssetData& asset,
			const Skeleton& skeleton,
			const VansAnimatorClipResolver& clipResolver,
			const VansAnimatorMaskResolver& maskResolver,
			const VansAnimatorRuntimeCompileOptions& options,
			std::string& error);
	};
}
