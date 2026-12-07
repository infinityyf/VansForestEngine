#pragma once

#include <utility>

namespace VansGraphics
{
	enum class VansCurveModifyMode { Blend, Scale };
	enum class VansAdditivePoseMode { LocalSpherical, LocalLinear, MeshRotationLinear, LocalSphericalLeft };
	struct VansAnimGraphNodeLayout
	{
		float x = 0.0f;
		float y = 0.0f;
	};

	enum class VansAnimGraphNodeType
	{
		Entry,
		Output,
		Clip,
		Blend,
		Blend1D,
		BlendSpace2D,
		IfCondition,
		Switch,
		BlendListByEnum,
		AdditiveBlend,
		SpeedScale,
		StateMachine,
		MotionMatching,
		Slot,
		TargetPoseInput,
		Goal,
		AimConstraint,
		Grounding,
		LimbIK,
		ChainIK,
		PoseCheckpoint,
		RotationDistribution,
		SaveCachedPose,
		UseCachedPose,
		PoseSnapshot,
		PoseHistoryBlend,
		LayeredBlendPerBone,
		MultiWayBlend,
		Inertialization,
		ModifyCurve,
		ComponentBoneScale,
		ComponentBoneTransform,
		SplineIK
	};

	inline constexpr std::pair<VansAnimGraphNodeType, const char*> VansAnimGraphNodeTypeNames[] = {
		{ VansAnimGraphNodeType::Entry, "Entry" },
		{ VansAnimGraphNodeType::Output, "Output" },
		{ VansAnimGraphNodeType::Clip, "Clip" },
		{ VansAnimGraphNodeType::Blend, "Blend" },
		{ VansAnimGraphNodeType::Blend1D, "Blend1D" },
		{ VansAnimGraphNodeType::BlendSpace2D, "BlendSpace2D" },
		{ VansAnimGraphNodeType::IfCondition, "IfCondition" },
		{ VansAnimGraphNodeType::Switch, "Switch" },
		{ VansAnimGraphNodeType::BlendListByEnum, "BlendListByEnum" },
		{ VansAnimGraphNodeType::AdditiveBlend, "AdditiveBlend" },
		{ VansAnimGraphNodeType::SpeedScale, "SpeedScale" },
		{ VansAnimGraphNodeType::StateMachine, "StateMachine" },
		{ VansAnimGraphNodeType::MotionMatching, "MotionMatching" },
		{ VansAnimGraphNodeType::Slot, "Slot" },
		{ VansAnimGraphNodeType::TargetPoseInput, "TargetPoseInput" },
		{ VansAnimGraphNodeType::Goal, "Goal" },
		{ VansAnimGraphNodeType::AimConstraint, "AimConstraint" },
		{ VansAnimGraphNodeType::Grounding, "Grounding" },
		{ VansAnimGraphNodeType::LimbIK, "LimbIK" },
		{ VansAnimGraphNodeType::ChainIK, "ChainIK" },
		{ VansAnimGraphNodeType::PoseCheckpoint, "PoseCheckpoint" },
		{ VansAnimGraphNodeType::RotationDistribution, "RotationDistribution" },
		{ VansAnimGraphNodeType::SaveCachedPose, "SaveCachedPose" },
		{ VansAnimGraphNodeType::UseCachedPose, "UseCachedPose" },
		{ VansAnimGraphNodeType::PoseSnapshot, "PoseSnapshot" },
		{ VansAnimGraphNodeType::PoseHistoryBlend, "PoseHistoryBlend" },
		{ VansAnimGraphNodeType::LayeredBlendPerBone, "LayeredBlendPerBone" },
		{ VansAnimGraphNodeType::MultiWayBlend, "MultiWayBlend" },
		{ VansAnimGraphNodeType::Inertialization, "Inertialization" },
		{ VansAnimGraphNodeType::ModifyCurve, "ModifyCurve" },
		{ VansAnimGraphNodeType::ComponentBoneScale, "ComponentBoneScale" },
		{ VansAnimGraphNodeType::ComponentBoneTransform, "ComponentBoneTransform" },
		{ VansAnimGraphNodeType::SplineIK, "SplineIK" }
	};

	constexpr const char* VansAnimGraphNodeTypeName(VansAnimGraphNodeType type)
	{
		for (const auto& [nodeType, name] : VansAnimGraphNodeTypeNames)
			if (nodeType == type) return name;
		return "Unknown";
	}
}
