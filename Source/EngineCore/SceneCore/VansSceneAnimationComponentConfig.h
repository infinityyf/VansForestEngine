#pragma once

#include "../AnimationCore/MotionMatching/VansMotionMatching.h"
#include "../AnimationCore/Procedural/VansProceduralTypes.h"
#include "../AnimationCore/VansLocalAnimator.h"

#include <optional>
#include <string>
#include <vector>

namespace Vans
{
	struct VansSceneRagdollComponentConfig
	{
		std::string profileGuid;
		std::string driveMode = "animation";
		float blendWeight = 0.0f;
	};

	struct VansSceneAnimationRetargetConfig
	{
		bool enabled = false;
		std::string profileGuid;
		std::string sourceModelGuid;
		std::string sourceAnimatorGuid;
		bool debugDraw = false;
	};

	struct VansSceneAnimationComponentConfig
	{
		bool valid = false;
		std::string validationError;
		bool enabled = true;
		std::string meshGroup;
		std::string animatorGuid;
		std::vector<VansGraphics::VansLocalAnimatorDefinition> localAnimators;
		std::string rigGuid;
		std::vector<VansGraphics::VansAnimationTargetBinding> targetBindings;
		std::string externClips;
		bool rootMotion = false;
		bool extractGraphRootMotion = true;
		bool normalizeRootPose = true;
		bool autoPlay = true;
		bool loop = true;
		std::string rootBone;
		std::string name;
		std::optional<VansSceneAnimationRetargetConfig> retarget;
		std::optional<VansCharacterMotionSettings> motionModel;
		std::optional<VansGraphics::MotionMatchingSettings> motionMatching;
		std::optional<VansSceneRagdollComponentConfig> ragdoll;
	};
}
