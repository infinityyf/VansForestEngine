#include "AnimationAuthoringBridge.h"

#include "../../AnimationCore/VansAnimatorIO.h"
#include "../../AnimationCore/Storage/VansAnimationRigStorage.h"
#include "../../AnimationCore/Storage/VansBoneMaskStorage.h"
#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../AssetCore/VansAssetGuid.h"

#include <algorithm>
#include <nlohmann/json.hpp>

namespace Vans::EditorAPI
{
	AnimationSplineIKSettingsDTO::AnimationSplineIKSettingsDTO()
	{
		const VansGraphics::VansSplineIKSettings defaults;
		weight = defaults.weight; rollDegrees = defaults.rollDegrees;
		startTwistDegrees = defaults.startTwistDegrees; endTwistDegrees = defaults.endTwistDegrees;
		positionTolerance = defaults.positionTolerance;
	}

	namespace
	{
		template<typename To, typename From>
		To BridgeEnum(From value)
		{
			return static_cast<To>(static_cast<int>(value));
		}

		static_assert(static_cast<int>(AnimatorParamType::Quaternion) ==
			static_cast<int>(VansGraphics::AnimatorParamType::Quaternion));
		static_assert(static_cast<int>(CompareOp::LessEqual) ==
			static_cast<int>(VansGraphics::CompareOp::LessEqual));
		static_assert(static_cast<int>(VansLayerSyncMode::SyncedGraph) ==
			static_cast<int>(VansGraphics::VansLayerSyncMode::SyncedGraph));

		VansBoneMaskDocumentDTO ToDTO(const VansGraphics::VansBoneMaskAsset& source);
		VansGraphics::VansBoneMaskAsset ToNative(const VansBoneMaskDocumentDTO& source);

		AnimationVector3DTO ToDTO(const glm::vec3& value)
		{
			return { value.x, value.y, value.z };
		}

		AnimationQuaternionDTO ToDTO(const glm::quat& value)
		{
			return { value.x, value.y, value.z, value.w };
		}

		glm::vec3 ToNative(const AnimationVector3DTO& value)
		{
			return { value.x, value.y, value.z };
		}

		glm::quat ToNative(const AnimationQuaternionDTO& value)
		{
			return { value.w, value.x, value.y, value.z };
		}

		AnimationGoalDefinitionDTO ToDTO(const VansGraphics::VansGraphGoalDefinition& source)
		{
			AnimationGoalDefinitionDTO result;
			result.goalId = source.goalId;
			result.source = BridgeEnum<AnimationGoalSource>(source.source);
			result.binding = source.binding;
			result.boneName = source.boneName;
			result.poleBoneName = source.poleBoneName;
			result.poleOffsetLocal = ToDTO(source.poleOffsetLocal);
			result.positionParameter = source.positionParameter;
			result.rotationParameter = source.rotationParameter;
			result.weightParameter = source.weightParameter;
			result.weightCurve = source.weightCurve;
			result.offsetWeightCurve = source.offsetWeightCurve;
			result.fixedPositionModel = ToDTO(source.fixedPositionModel);
			result.fixedRotationModel = ToDTO(source.fixedRotationModel);
			result.fixedPositionWeight = source.fixedPositionWeight;
			result.fixedRotationWeight = source.fixedRotationWeight;
			return result;
		}

		VansGraphics::VansGraphGoalDefinition ToNative(const AnimationGoalDefinitionDTO& source)
		{
			VansGraphics::VansGraphGoalDefinition result;
			result.goalId = source.goalId;
			result.source = BridgeEnum<VansGraphics::VansGraphGoalSource>(source.source);
			result.binding = source.binding;
			result.boneName = source.boneName;
			result.poleBoneName = source.poleBoneName;
			result.poleOffsetLocal = ToNative(source.poleOffsetLocal);
			result.positionParameter = source.positionParameter;
			result.rotationParameter = source.rotationParameter;
			result.weightParameter = source.weightParameter;
			result.weightCurve = source.weightCurve;
			result.offsetWeightCurve = source.offsetWeightCurve;
			result.fixedPositionModel = ToNative(source.fixedPositionModel);
			result.fixedRotationModel = ToNative(source.fixedRotationModel);
			result.fixedPositionWeight = source.fixedPositionWeight;
			result.fixedRotationWeight = source.fixedRotationWeight;
			return result;
		}

		AnimationGroundingSettingsDTO ToDTO(const VansGraphics::VansGroundingSettings& source)
		{
			AnimationGroundingSettingsDTO result;
			result.contacts = source.contacts;
			result.query.profile = source.query.profile;
			result.query.startDistanceAgainstApproach = source.query.startDistanceAgainstApproach;
			result.query.endDistanceAlongApproach = source.query.endDistanceAlongApproach;
			result.query.maxStepUp = source.query.maxStepUp;
			result.query.maxStepDown = source.query.maxStepDown;
			result.query.maxSlopeDegrees = source.query.maxSlopeDegrees;
			result.query.maxPlaneResidual = source.query.maxPlaneResidual;
			result.query.maxNormalDeviationDegrees = source.query.maxNormalDeviationDegrees;
			result.plantSignal = source.plantSignal;
			result.plant.lockEnabled = source.plant.lockEnabled;
			result.plant.enterPhase = source.plant.enterPhase;
			result.plant.exitPhase = source.plant.exitPhase;
			result.plant.unplantDistance = source.plant.unplantDistance;
			result.plant.replantDistance = source.plant.replantDistance;
			result.plant.unplantAngleDegrees = source.plant.unplantAngleDegrees;
			result.plant.replantAngleDegrees = source.plant.replantAngleDegrees;
			result.plant.pivot = BridgeEnum<AnimationPlantPivot>(source.plant.pivot);
			result.plant.weightHalfLife = source.plant.weightHalfLife;
			result.alignment.fullContactHeight = source.alignment.fullContactHeight;
			result.alignment.contactFadeHeight = source.alignment.contactFadeHeight;
			result.alignment.normalHalfLife = source.alignment.normalHalfLife;
			result.alignment.rotationWeight = source.alignment.rotationWeight;
			result.pelvis.maxUpOffset = source.pelvis.maxUpOffset;
			result.pelvis.maxDownOffset = source.pelvis.maxDownOffset;
			result.pelvis.maxHorizontalOffset = source.pelvis.maxHorizontalOffset;
			result.pelvis.halfLife = source.pelvis.halfLife;
			result.weight = source.weight;
			return result;
		}

		VansGraphics::VansGroundingSettings ToNative(const AnimationGroundingSettingsDTO& source)
		{
			VansGraphics::VansGroundingSettings result;
			result.contacts = source.contacts;
			result.query.profile = source.query.profile;
			result.query.startDistanceAgainstApproach = source.query.startDistanceAgainstApproach;
			result.query.endDistanceAlongApproach = source.query.endDistanceAlongApproach;
			result.query.maxStepUp = source.query.maxStepUp;
			result.query.maxStepDown = source.query.maxStepDown;
			result.query.maxSlopeDegrees = source.query.maxSlopeDegrees;
			result.query.maxPlaneResidual = source.query.maxPlaneResidual;
			result.query.maxNormalDeviationDegrees = source.query.maxNormalDeviationDegrees;
			result.plantSignal = source.plantSignal;
			result.plant.lockEnabled = source.plant.lockEnabled;
			result.plant.enterPhase = source.plant.enterPhase;
			result.plant.exitPhase = source.plant.exitPhase;
			result.plant.unplantDistance = source.plant.unplantDistance;
			result.plant.replantDistance = source.plant.replantDistance;
			result.plant.unplantAngleDegrees = source.plant.unplantAngleDegrees;
			result.plant.replantAngleDegrees = source.plant.replantAngleDegrees;
			result.plant.pivot = BridgeEnum<VansGraphics::VansPlantPivot>(source.plant.pivot);
			result.plant.weightHalfLife = source.plant.weightHalfLife;
			result.alignment.fullContactHeight = source.alignment.fullContactHeight;
			result.alignment.contactFadeHeight = source.alignment.contactFadeHeight;
			result.alignment.normalHalfLife = source.alignment.normalHalfLife;
			result.alignment.rotationWeight = source.alignment.rotationWeight;
			result.pelvis.maxUpOffset = source.pelvis.maxUpOffset;
			result.pelvis.maxDownOffset = source.pelvis.maxDownOffset;
			result.pelvis.maxHorizontalOffset = source.pelvis.maxHorizontalOffset;
			result.pelvis.halfLife = source.pelvis.halfLife;
			result.weight = source.weight;
			return result;
		}

		TransitionConditionDTO ToDTO(const VansGraphics::TransitionCondition& source)
		{
			return { source.paramName, BridgeEnum<CompareOp>(source.op),
				source.floatVal, source.boolVal, source.intVal, BridgeEnum<AnimatorConditionSource>(source.source), source.machineNodeId };
		}

		VansGraphics::TransitionCondition ToNative(const TransitionConditionDTO& source)
		{
			return { source.paramName, BridgeEnum<VansGraphics::CompareOp>(source.op),
				source.floatVal, source.boolVal, source.intVal, BridgeEnum<VansGraphics::AnimatorConditionSource>(source.source), source.machineNodeId };
		}

		AnimatorStateDTO ToDTO(const VansGraphics::AnimatorState& source)
		{
			return { source.name, source.clipName, source.speed, source.loop,
				source.rootMotion, source.startTime, source.endTime, source.poseNodeId, source.speedParameter, source.alwaysResetOnEntry, source.conduit, source.entryConditionParameter, source.enteredEvent, source.leftEvent, source.fullyBlendedEvent };
		}

		VansGraphics::AnimatorState ToNative(const AnimatorStateDTO& source)
		{
			return { source.name, source.clipName, source.speed, source.loop,
				source.rootMotion, source.startTime, source.endTime, source.poseNodeId, source.speedParameter, source.alwaysResetOnEntry, source.conduit, source.entryConditionParameter, source.enteredEvent, source.leftEvent, source.fullyBlendedEvent };
		}

		AnimatorTransitionDTO ToDTO(const VansGraphics::AnimatorTransition& source)
		{
			AnimatorTransitionDTO result;
			result.fromState = source.fromState; result.toState = source.toState;
			result.blendDuration = source.blendDuration; result.hasExitTime = source.hasExitTime;
			result.exitTime = source.exitTime;
			for (const auto& condition : source.conditions)
				result.conditions.push_back(ToDTO(condition));
			result.requireSourceFullyBlended = source.requireSourceFullyBlended;
			result.requireRelevantClipFinished = source.requireRelevantClipFinished;
			result.automaticRemainingTime = source.automaticRemainingTime;
			result.matchAnyCondition = source.matchAnyCondition;
			result.inertialization = source.inertialization;
			result.boneBlendFactors = source.boneBlendFactors;
			result.startEvent = source.startEvent; result.endEvent = source.endEvent; result.interruptEvent = source.interruptEvent;
			for (const auto& key : source.durationScaleCurve)
				result.durationScaleCurve.push_back({ key.time, key.value, key.arriveTangent, key.leaveTangent });
			for (const auto& key : source.blendCurve)
				result.blendCurve.push_back({ key.time, key.value, key.arriveTangent, key.leaveTangent });
			return result;
		}

		VansGraphics::AnimatorTransition ToNative(const AnimatorTransitionDTO& source)
		{
			VansGraphics::AnimatorTransition result;
			result.fromState = source.fromState; result.toState = source.toState;
			result.blendDuration = source.blendDuration; result.hasExitTime = source.hasExitTime;
			result.exitTime = source.exitTime;
			for (const auto& condition : source.conditions)
				result.conditions.push_back(ToNative(condition));
			result.requireSourceFullyBlended = source.requireSourceFullyBlended;
			result.requireRelevantClipFinished = source.requireRelevantClipFinished;
			result.automaticRemainingTime = source.automaticRemainingTime;
			result.matchAnyCondition = source.matchAnyCondition;
			result.inertialization = source.inertialization;
			result.boneBlendFactors = source.boneBlendFactors;
			result.startEvent = source.startEvent; result.endEvent = source.endEvent; result.interruptEvent = source.interruptEvent;
			for (const auto& key : source.durationScaleCurve)
				result.durationScaleCurve.push_back({ key.time, key.value, key.arriveTangent, key.leaveTangent });
			for (const auto& key : source.blendCurve)
				result.blendCurve.push_back({ key.time, key.value, key.arriveTangent, key.leaveTangent });
			return result;
		}

		std::unique_ptr<AnimationNodeDTO> ToDTO(const VansGraphics::VansAnimGraphNode& source)
		{
			auto result = AnimationGraphDTO::CreateNodeByType(
				source.GetType());
			if (!result)
				return nullptr;
			result->m_NodeId = source.GetNodeId();
			result->m_Name = source.GetName();
			result->m_EditorLayout.x = source.m_EditorLayout.x;
			result->m_EditorLayout.y = source.m_EditorLayout.y;

			switch (source.GetType())
			{
			case VansGraphics::VansAnimGraphNodeType::Clip:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphClipNode&>(source);
				result->m_ClipName = n.m_ClipName; result->m_Speed = n.m_Speed; result->m_Loop = n.m_Loop;
				result->m_SampleTimeParameter = n.m_SampleTimeParameter;
				result->m_SampleTime = n.m_SampleTime;
				result->m_SampleTimeOutputs = n.m_SampleTimeOutputs;
				result->m_SampleEpochParameter = n.m_SampleEpochParameter;
				result->m_SampleFromZeroOnEpoch=n.m_SampleFromZeroOnEpoch;
				result->m_RootMotionReferenceSpace=n.m_RootMotionReferenceSpace;
				result->m_StartPosition = n.m_StartPosition;
				result->m_LoopParameter = n.m_LoopParameter;
				result->m_AdditiveReferenceTime = n.m_AdditiveReferenceTime;
				result->m_AdditiveReferenceClip = n.m_AdditiveReferenceClip;
				result->m_AdditiveMode=n.m_AdditiveMode;
				result->m_SyncGroup = n.m_SyncGroup;
				result->m_RootMotion = n.m_RootMotion;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::Blend:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphBlendNode&>(source);
				result->m_ParamName = n.m_ParamName; result->m_FixedAlpha = n.m_FixedAlpha; result->m_UseParam = n.m_UseParam;
				result->m_MapAlpha = n.m_MapAlpha; result->m_InterpolateAlpha = n.m_InterpolateAlpha; result->m_AlphaInMin = n.m_AlphaInMin; result->m_AlphaInMax = n.m_AlphaInMax; result->m_AlphaOutMin = n.m_AlphaOutMin; result->m_AlphaOutMax = n.m_AlphaOutMax; result->m_AlphaSpeedIncreasing = n.m_AlphaSpeedIncreasing; result->m_AlphaSpeedDecreasing = n.m_AlphaSpeedDecreasing;
				result->m_LinearRotationBlend = n.m_LinearRotationBlend;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::Blend1D:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphBlend1DNode&>(source);
				result->m_ParamName = n.m_ParamName; result->m_Thresholds = n.m_Thresholds;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::MultiWayBlend:
				result->m_WeightParameters = static_cast<const VansGraphics::AnimGraphMultiWayBlendNode&>(source).m_WeightParameters;
				break;
			case VansGraphics::VansAnimGraphNodeType::ModifyCurve:
			{
				const auto& n=static_cast<const VansGraphics::AnimGraphModifyCurveNode&>(source);
				result->m_CurveMode=n.m_Mode; result->m_CurveAlpha=n.m_Alpha; result->m_CurveAlphaParameter=n.m_AlphaParameter;
				for (const auto& c:n.m_Curves) result->m_Curves.push_back({c.name,c.value,c.parameter});
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::ComponentBoneScale:
			{
				const auto& n=static_cast<const VansGraphics::AnimGraphComponentBoneScaleNode&>(source);
				result->m_BoneScaleName=n.m_BoneName;
				result->m_BoneScaleX=n.m_Scale.x;result->m_BoneScaleY=n.m_Scale.y;result->m_BoneScaleZ=n.m_Scale.z;
				result->m_BoneScaleAlpha=n.m_Alpha;result->m_BoneScaleAlphaParameter=n.m_AlphaParameter;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::ComponentBoneTransform:
			{
				const auto& n=static_cast<const VansGraphics::AnimGraphComponentBoneTransformNode&>(source);
				result->m_BoneTransformName=n.m_BoneName;
				result->m_BonePositionParameter=n.m_PositionParameter;
				result->m_BoneRotationParameter=n.m_RotationParameter;
				result->m_BoneTransformAlphaParameter=n.m_AlphaParameter;
				result->m_BoneTransformAlpha=n.m_Alpha;
				result->m_BonePositionAdditive=n.m_PositionAdditive;
				result->m_BoneRotationAdditive=n.m_RotationAdditive;
				result->m_BoneTransformWorldSpace=n.m_WorldSpace;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::BlendSpace2D:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphBlendSpace2DNode&>(source);
				result->m_XParamName = n.m_XParamName;
				result->m_YParamName = n.m_YParamName;
				result->m_BilinearGrid = n.m_BilinearGrid;
				result->m_SampleGrid.columns=n.m_SampleGrid.columns;
				result->m_SampleGrid.rows=n.m_SampleGrid.rows;
				result->m_SampleGrid.minX=n.m_SampleGrid.minX;
				result->m_SampleGrid.maxX=n.m_SampleGrid.maxX;
				result->m_SampleGrid.minY=n.m_SampleGrid.minY;
				result->m_SampleGrid.maxY=n.m_SampleGrid.maxY;
				for(const auto& cell:n.m_SampleGrid.cells)
				{
					result->m_SampleGrid.cells.emplace_back();
					for(const auto& entry:cell)result->m_SampleGrid.cells.back().push_back({entry.sampleIndex,entry.weight});
				}
				result->m_CubicFilterWindowX = n.m_CubicFilterWindowX;
				result->m_CubicFilterWindowY = n.m_CubicFilterWindowY;
				result->m_SynchronizeSamples = n.m_SynchronizeSamples;
				result->m_SyncGroup = n.m_SyncGroup;
				result->m_StartPosition = n.m_StartPosition;
				result->m_BlendSpaceSamples.clear();
				for (const auto& sample : n.m_Samples)
					result->m_BlendSpaceSamples.push_back({ sample.x, sample.y });
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::IfCondition:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphIfConditionNode&>(source);
				result->m_ParamName = n.m_ParamName; result->m_CompareOp = BridgeEnum<CompareOp>(n.m_CompareOp);
				result->m_FloatVal = n.m_FloatVal; result->m_BoolVal = n.m_BoolVal; result->m_IntVal = n.m_IntVal;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::Switch:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphSwitchNode&>(source);
				result->m_ParamName = n.m_ParamName; result->m_CaseCount = n.m_CaseCount;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::BlendListByEnum:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphBlendListByEnumNode&>(source);
				result->m_ParamName = n.m_ParamName;
				result->m_EnumValues = n.m_EnumValues;
				result->m_BlendTimes = n.m_BlendTimes;
				result->m_HermiteCubic = n.m_HermiteCubic;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::AdditiveBlend:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphAdditiveBlendNode&>(source);
				result->m_AdditiveMode = n.m_AdditiveMode;
				result->m_ParamName = n.m_ParamName; result->m_FixedWeight = n.m_FixedWeight; result->m_UseParam = n.m_UseParam;
				result->m_UseAdditiveBoneMask=n.m_UseBoneMask;result->m_AdditiveBoneMask=ToDTO(n.m_BoneMask);
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::Inertialization:
				result->m_TeleportDistance = static_cast<const VansGraphics::AnimGraphInertializationNode&>(source).m_TeleportDistance;
				result->m_TriggerParameter = static_cast<const VansGraphics::AnimGraphInertializationNode&>(source).m_TriggerParameter;
				result->m_DurationParameter = static_cast<const VansGraphics::AnimGraphInertializationNode&>(source).m_DurationParameter;
				result->m_Duration = static_cast<const VansGraphics::AnimGraphInertializationNode&>(source).m_Duration;
				break;
			case VansGraphics::VansAnimGraphNodeType::SpeedScale:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphSpeedScaleNode&>(source);
				result->m_ParamName = n.m_ParamName; result->m_FixedSpeed = n.m_FixedSpeed; result->m_UseParam = n.m_UseParam;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::StateMachine:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphStateMachineNode&>(source);
				for (const auto& state : n.m_States) result->m_States.push_back(ToDTO(state));
				for (const auto& transition : n.m_Transitions) result->m_Transitions.push_back(ToDTO(transition));
				result->m_DefaultStateName = n.m_DefaultStateName;
				result->m_SkipFirstUpdateTransition = n.m_SkipFirstUpdateTransition;
				result->m_MaxTransitionsPerFrame = n.m_MaxTransitionsPerFrame;
				result->m_LinearRotationBlend = n.m_LinearRotationBlend;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::MotionMatching:
				result->m_EnableFallbackInput = static_cast<const VansGraphics::AnimGraphMotionMatchingNode&>(source).m_EnableFallbackInput; break;
			case VansGraphics::VansAnimGraphNodeType::Slot:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphSlotNode&>(source);
				result->m_SlotId = n.m_SlotId; result->m_EnableFallbackInput = n.m_EnableFallbackInput;
				result->m_LinearRotationBlend = n.m_LinearRotationBlend;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::PoseCheckpoint:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphPoseCheckpointNode&>(source);
				result->m_CheckpointId = n.m_CheckpointId;
				result->m_CheckpointBones = n.m_Bones;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::Goal:
			{
				result->m_Goal = ToDTO(static_cast<const VansGraphics::AnimGraphGoalNode&>(source).m_Goal);
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::AimConstraint:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphAimConstraintNode&>(source);
				result->m_ChainId = n.m_ChainId;
				result->m_Target = ToDTO(n.m_Target);
				result->m_DirectionParameter = n.m_DirectionParameter;
				result->m_DirectionWeightParameter = n.m_DirectionWeightParameter;
				result->m_DirectionIsWorldSpace = n.m_DirectionIsWorldSpace;
				result->m_PivotBone = n.m_PivotBone;
				result->m_GeometryBone = n.m_GeometryBone;
				result->m_TargetIsWorldSpace = n.m_TargetIsWorldSpace;
				result->m_AimSettings.muzzleLocal = ToDTO(n.m_Settings.muzzleLocal);
				result->m_AimSettings.barrelLocal = ToDTO(n.m_Settings.barrelLocal);
				result->m_AimSettings.mode = static_cast<AnimationAimConstraintMode>(n.m_Settings.mode);
				result->m_AimSettings.minYawDegrees = n.m_Settings.yawLimitDegrees.x;
				result->m_AimSettings.maxYawDegrees = n.m_Settings.yawLimitDegrees.y;
				result->m_AimSettings.minPitchDegrees = n.m_Settings.pitchLimitDegrees.x;
				result->m_AimSettings.maxPitchDegrees = n.m_Settings.pitchLimitDegrees.y;
				result->m_AimSettings.maxAngularSpeedDegrees = n.m_Settings.maxAngularSpeedDegrees;
				result->m_AimSettings.weight = n.m_Settings.weight;
				result->m_TargetHalfLife = n.m_TargetHalfLife;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::Grounding:
			{
				result->m_GroundingSettings = ToDTO(
					static_cast<const VansGraphics::AnimGraphGroundingNode&>(source).m_Settings);
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::LimbIK:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphLimbIKNode&>(source);
				result->m_ChainIds = n.m_ChainIds;
				result->m_LimbSettings.tipRotationMode = BridgeEnum<AnimationLimbTipRotationMode>(n.m_Settings.tipRotationMode);
				result->m_LimbSettings.positionTolerance = n.m_Settings.positionTolerance;
				result->m_LimbSettings.weight = n.m_Settings.weight;
				result->m_LimbSettings.commitClampedPose = n.m_Settings.commitClampedPose;
				result->m_LimbSettings.linearPoseBlend = n.m_Settings.linearPoseBlend;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::SplineIK:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphSplineIKNode&>(source);
				result->m_SplineChainId = n.m_SplineChainId;
				for (const auto& point : n.m_ControlPoints) result->m_ControlPoints.push_back(ToDTO(point));
				result->m_SplineSettings.weight = n.m_Settings.weight;
				result->m_SplineSettings.rollDegrees = n.m_Settings.rollDegrees;
				result->m_SplineSettings.startTwistDegrees = n.m_Settings.startTwistDegrees;
				result->m_SplineSettings.endTwistDegrees = n.m_Settings.endTwistDegrees;
				result->m_SplineSettings.positionTolerance = n.m_Settings.positionTolerance;
				result->m_SplineWeightParameter = n.m_WeightParameter;
				result->m_RollParameter = n.m_RollParameter;
				result->m_StartTwistParameter = n.m_StartTwistParameter;
				result->m_EndTwistParameter = n.m_EndTwistParameter;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::RotationDistribution:
				result->m_RotationProfileId = static_cast<const VansGraphics::AnimGraphRotationDistributionNode&>(source).m_RotationProfileId;
				break;
			case VansGraphics::VansAnimGraphNodeType::ChainIK:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphChainIKNode&>(source);
				result->m_ChainIds = n.m_ChainIds;
				result->m_ChainSettings.maxIterations = n.m_Settings.maxIterations;
				result->m_ChainSettings.positionTolerance = n.m_Settings.positionTolerance;
				result->m_ChainSettings.weight = n.m_Settings.weight;
				result->m_ChainSettings.commitClampedPose = n.m_Settings.commitClampedPose;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::SaveCachedPose:
				result->m_CacheName = static_cast<const VansGraphics::AnimGraphSaveCachedPoseNode&>(source).m_CacheName;
				break;
			case VansGraphics::VansAnimGraphNodeType::UseCachedPose:
				result->m_CacheName = static_cast<const VansGraphics::AnimGraphUseCachedPoseNode&>(source).m_CacheName;
				break;
			case VansGraphics::VansAnimGraphNodeType::PoseSnapshot:
				result->m_CacheName = static_cast<const VansGraphics::AnimGraphPoseSnapshotNode&>(source).m_SnapshotName;
				break;
			case VansGraphics::VansAnimGraphNodeType::PoseHistoryBlend:
			{
				const auto& n=static_cast<const VansGraphics::AnimGraphPoseHistoryBlendNode&>(source);
				result->m_HistoryRevisionParameter=n.m_RevisionParameter;result->m_HistoryAlphaParameter=n.m_AlphaParameter;result->m_HistoryModeParameter=n.m_ModeParameter;
				result->m_HistoryMaskIndexParameter=n.m_MaskIndexParameter;result->m_HistoryActiveParameter=n.m_ActiveParameter;
				result->m_HistoryOutputWeightParameter=n.m_OutputWeightParameter;result->m_HistoryRetainCurrentMaskWeights=n.m_RetainCurrentMaskWeights;
				result->m_HistorySnapshotName=n.m_HistorySnapshotName;result->m_HistorySnapshotParameter=n.m_HistorySnapshotParameter;
				result->m_HistoryUnionCoverage=n.m_UnionMaskCoverage;result->m_HistoryAlignRootChildren=n.m_AlignRootChildren;result->m_HistoryDampingSeconds=n.m_DampingSeconds;
				for(const auto& mask:n.m_Masks)result->m_HistoryMasks.push_back(ToDTO(mask));result->m_HistoryDampingMask=ToDTO(n.m_DampingMask);break;
			}
			case VansGraphics::VansAnimGraphNodeType::LayeredBlendPerBone:
			{
				const auto& n = static_cast<const VansGraphics::AnimGraphLayeredBlendPerBoneNode&>(source);
				result->m_LayerMask = ToDTO(n.m_Mask);
				result->m_LayerBlendMode = BridgeEnum<VansLayerBlendMode>(n.m_BlendMode);
				result->m_LayerCurveMode = BridgeEnum<VansLayerCurveMode>(n.m_CurveBlendMode);
				result->m_LayerRotationSpace = BridgeEnum<VansRotationBlendSpace>(n.m_RotationSpace);
				result->m_LinearRotationBlend = n.m_LinearRotationBlend;
				result->m_LayerWeightParameter = n.m_WeightParameter;
				result->m_LayerFixedWeight = n.m_FixedWeight;
				result->m_UseLayerWeightParameter = n.m_UseWeightParameter;
				result->m_ApplyLayerAdditiveInput = n.m_ApplyAdditiveInput;
				result->m_MeshSpaceRotationOnly = n.m_MeshSpaceRotationOnly;
				break;
			}
			default: break;
			}
			return result;
		}

		std::unique_ptr<VansGraphics::VansAnimGraphNode> ToNative(const AnimationNodeDTO& source)
		{
			auto result = VansGraphics::VansAnimGraph::CreateNodeByType(
				source.m_Type);
			if (!result)
				return nullptr;
			result->SetName(source.m_Name);
			result->m_EditorLayout.x = source.m_EditorLayout.x;
			result->m_EditorLayout.y = source.m_EditorLayout.y;

			switch (result->GetType())
			{
			case VansGraphics::VansAnimGraphNodeType::Clip:
			{
				auto& n = static_cast<VansGraphics::AnimGraphClipNode&>(*result);
				n.m_ClipName = source.m_ClipName; n.m_Speed = source.m_Speed; n.m_Loop = source.m_Loop;
				n.m_SampleTimeParameter = source.m_SampleTimeParameter;
				n.m_SampleTime = source.m_SampleTime;
				n.m_SampleTimeOutputs = source.m_SampleTimeOutputs;
				n.m_SampleEpochParameter = source.m_SampleEpochParameter;
				n.m_SampleFromZeroOnEpoch=source.m_SampleFromZeroOnEpoch;
				n.m_RootMotionReferenceSpace=source.m_RootMotionReferenceSpace;
				n.m_StartPosition = source.m_StartPosition;
				n.m_LoopParameter = source.m_LoopParameter;
				n.m_AdditiveReferenceTime = source.m_AdditiveReferenceTime;
				n.m_AdditiveReferenceClip = source.m_AdditiveReferenceClip;
				n.m_AdditiveMode=source.m_AdditiveMode;
				n.m_SyncGroup = source.m_SyncGroup;
				n.m_RootMotion = source.m_RootMotion;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::Blend:
			{
				auto& n = static_cast<VansGraphics::AnimGraphBlendNode&>(*result);
				n.m_ParamName = source.m_ParamName; n.m_FixedAlpha = source.m_FixedAlpha; n.m_UseParam = source.m_UseParam;
				n.m_MapAlpha = source.m_MapAlpha; n.m_InterpolateAlpha = source.m_InterpolateAlpha; n.m_AlphaInMin = source.m_AlphaInMin; n.m_AlphaInMax = source.m_AlphaInMax; n.m_AlphaOutMin = source.m_AlphaOutMin; n.m_AlphaOutMax = source.m_AlphaOutMax; n.m_AlphaSpeedIncreasing = source.m_AlphaSpeedIncreasing; n.m_AlphaSpeedDecreasing = source.m_AlphaSpeedDecreasing;
				n.m_LinearRotationBlend = source.m_LinearRotationBlend;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::Blend1D:
			{
				auto& n = static_cast<VansGraphics::AnimGraphBlend1DNode&>(*result);
				n.m_ParamName = source.m_ParamName; n.m_Thresholds = source.m_Thresholds;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::MultiWayBlend:
				static_cast<VansGraphics::AnimGraphMultiWayBlendNode&>(*result).m_WeightParameters = source.m_WeightParameters;
				break;
			case VansGraphics::VansAnimGraphNodeType::ModifyCurve:
			{
				auto& n=static_cast<VansGraphics::AnimGraphModifyCurveNode&>(*result);
				n.m_Mode=source.m_CurveMode; n.m_Alpha=source.m_CurveAlpha; n.m_AlphaParameter=source.m_CurveAlphaParameter;
				for (const auto& c:source.m_Curves) n.m_Curves.push_back({c.name,c.value,c.parameter});
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::ComponentBoneScale:
			{
				auto& n=static_cast<VansGraphics::AnimGraphComponentBoneScaleNode&>(*result);
				n.m_BoneName=source.m_BoneScaleName;
				n.m_Scale={source.m_BoneScaleX,source.m_BoneScaleY,source.m_BoneScaleZ};
				n.m_Alpha=source.m_BoneScaleAlpha;n.m_AlphaParameter=source.m_BoneScaleAlphaParameter;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::ComponentBoneTransform:
			{
				auto& n=static_cast<VansGraphics::AnimGraphComponentBoneTransformNode&>(*result);
				n.m_BoneName=source.m_BoneTransformName;
				n.m_PositionParameter=source.m_BonePositionParameter;
				n.m_RotationParameter=source.m_BoneRotationParameter;
				n.m_AlphaParameter=source.m_BoneTransformAlphaParameter;
				n.m_Alpha=source.m_BoneTransformAlpha;
				n.m_PositionAdditive=source.m_BonePositionAdditive;
				n.m_RotationAdditive=source.m_BoneRotationAdditive;
				n.m_WorldSpace=source.m_BoneTransformWorldSpace;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::BlendSpace2D:
			{
				auto& n = static_cast<VansGraphics::AnimGraphBlendSpace2DNode&>(*result);
				n.m_XParamName = source.m_XParamName;
				n.m_YParamName = source.m_YParamName;
				n.m_BilinearGrid = source.m_BilinearGrid;
				n.m_SampleGrid.columns=source.m_SampleGrid.columns;
				n.m_SampleGrid.rows=source.m_SampleGrid.rows;
				n.m_SampleGrid.minX=source.m_SampleGrid.minX;
				n.m_SampleGrid.maxX=source.m_SampleGrid.maxX;
				n.m_SampleGrid.minY=source.m_SampleGrid.minY;
				n.m_SampleGrid.maxY=source.m_SampleGrid.maxY;
				for(const auto& cell:source.m_SampleGrid.cells)
				{
					n.m_SampleGrid.cells.emplace_back();
					for(const auto& entry:cell)n.m_SampleGrid.cells.back().push_back({entry.sampleIndex,entry.weight});
				}
				n.m_CubicFilterWindowX = source.m_CubicFilterWindowX;
				n.m_CubicFilterWindowY = source.m_CubicFilterWindowY;
				n.m_SynchronizeSamples = source.m_SynchronizeSamples;
				n.m_SyncGroup = source.m_SyncGroup;
				n.m_StartPosition = source.m_StartPosition;
				for (const auto& sample : source.m_BlendSpaceSamples)
					n.m_Samples.push_back({ sample.x, sample.y });
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::IfCondition:
			{
				auto& n = static_cast<VansGraphics::AnimGraphIfConditionNode&>(*result);
				n.m_ParamName = source.m_ParamName; n.m_CompareOp = BridgeEnum<VansGraphics::CompareOp>(source.m_CompareOp);
				n.m_FloatVal = source.m_FloatVal; n.m_BoolVal = source.m_BoolVal; n.m_IntVal = source.m_IntVal;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::Switch:
			{
				auto& n = static_cast<VansGraphics::AnimGraphSwitchNode&>(*result);
				n.m_ParamName = source.m_ParamName; n.m_CaseCount = source.m_CaseCount;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::BlendListByEnum:
			{
				auto& n = static_cast<VansGraphics::AnimGraphBlendListByEnumNode&>(*result);
				n.m_ParamName = source.m_ParamName;
				n.m_EnumValues = source.m_EnumValues;
				n.m_BlendTimes = source.m_BlendTimes;
				n.m_HermiteCubic = source.m_HermiteCubic;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::AdditiveBlend:
			{
				auto& n = static_cast<VansGraphics::AnimGraphAdditiveBlendNode&>(*result);
				n.m_AdditiveMode = source.m_AdditiveMode;
				n.m_ParamName = source.m_ParamName; n.m_FixedWeight = source.m_FixedWeight; n.m_UseParam = source.m_UseParam;
				n.m_UseBoneMask=source.m_UseAdditiveBoneMask;n.m_BoneMask=ToNative(source.m_AdditiveBoneMask);
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::Inertialization:
				static_cast<VansGraphics::AnimGraphInertializationNode&>(*result).m_TeleportDistance = source.m_TeleportDistance;
				static_cast<VansGraphics::AnimGraphInertializationNode&>(*result).m_TriggerParameter = source.m_TriggerParameter;
				static_cast<VansGraphics::AnimGraphInertializationNode&>(*result).m_DurationParameter = source.m_DurationParameter;
				static_cast<VansGraphics::AnimGraphInertializationNode&>(*result).m_Duration = source.m_Duration;
				break;
			case VansGraphics::VansAnimGraphNodeType::SpeedScale:
			{
				auto& n = static_cast<VansGraphics::AnimGraphSpeedScaleNode&>(*result);
				n.m_ParamName = source.m_ParamName; n.m_FixedSpeed = source.m_FixedSpeed; n.m_UseParam = source.m_UseParam;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::StateMachine:
			{
				auto& n = static_cast<VansGraphics::AnimGraphStateMachineNode&>(*result);
				for (const auto& state : source.m_States) n.m_States.push_back(ToNative(state));
				for (const auto& transition : source.m_Transitions) n.m_Transitions.push_back(ToNative(transition));
				n.m_DefaultStateName = source.m_DefaultStateName;
				n.m_SkipFirstUpdateTransition = source.m_SkipFirstUpdateTransition;
				n.m_MaxTransitionsPerFrame = source.m_MaxTransitionsPerFrame;
				n.m_LinearRotationBlend = source.m_LinearRotationBlend;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::MotionMatching:
				static_cast<VansGraphics::AnimGraphMotionMatchingNode&>(*result).m_EnableFallbackInput = source.m_EnableFallbackInput; break;
			case VansGraphics::VansAnimGraphNodeType::Slot:
			{
				auto& n = static_cast<VansGraphics::AnimGraphSlotNode&>(*result);
				n.m_SlotId = source.m_SlotId; n.m_EnableFallbackInput = source.m_EnableFallbackInput;
				n.m_LinearRotationBlend = source.m_LinearRotationBlend;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::PoseCheckpoint:
			{
				auto& n = static_cast<VansGraphics::AnimGraphPoseCheckpointNode&>(*result);
				n.m_CheckpointId = source.m_CheckpointId;
				n.m_Bones = source.m_CheckpointBones;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::Goal:
			{
				static_cast<VansGraphics::AnimGraphGoalNode&>(*result).m_Goal = ToNative(source.m_Goal);
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::AimConstraint:
			{
				auto& n = static_cast<VansGraphics::AnimGraphAimConstraintNode&>(*result);
				n.m_ChainId = source.m_ChainId;
				n.m_Target = ToNative(source.m_Target);
				n.m_DirectionParameter = source.m_DirectionParameter;
				n.m_DirectionWeightParameter = source.m_DirectionWeightParameter;
				n.m_DirectionIsWorldSpace = source.m_DirectionIsWorldSpace;
				n.m_PivotBone = source.m_PivotBone;
				n.m_GeometryBone = source.m_GeometryBone;
				n.m_TargetIsWorldSpace = source.m_TargetIsWorldSpace;
				n.m_Settings.muzzleLocal = ToNative(source.m_AimSettings.muzzleLocal);
				n.m_Settings.barrelLocal = ToNative(source.m_AimSettings.barrelLocal);
				n.m_Settings.mode = static_cast<VansGraphics::VansAimConstraintMode>(source.m_AimSettings.mode);
				n.m_Settings.yawLimitDegrees = { source.m_AimSettings.minYawDegrees, source.m_AimSettings.maxYawDegrees };
				n.m_Settings.pitchLimitDegrees = { source.m_AimSettings.minPitchDegrees, source.m_AimSettings.maxPitchDegrees };
				n.m_Settings.maxAngularSpeedDegrees = source.m_AimSettings.maxAngularSpeedDegrees;
				n.m_Settings.weight = source.m_AimSettings.weight;
				n.m_TargetHalfLife = source.m_TargetHalfLife;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::Grounding:
			{
				static_cast<VansGraphics::AnimGraphGroundingNode&>(*result).m_Settings =
					ToNative(source.m_GroundingSettings);
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::LimbIK:
			{
				auto& n = static_cast<VansGraphics::AnimGraphLimbIKNode&>(*result);
				n.m_ChainIds = source.m_ChainIds;
				n.m_Settings.tipRotationMode = BridgeEnum<VansGraphics::VansLimbTipRotationMode>(source.m_LimbSettings.tipRotationMode);
				n.m_Settings.positionTolerance = source.m_LimbSettings.positionTolerance;
				n.m_Settings.weight = source.m_LimbSettings.weight;
				n.m_Settings.commitClampedPose = source.m_LimbSettings.commitClampedPose;
				n.m_Settings.linearPoseBlend = source.m_LimbSettings.linearPoseBlend;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::SplineIK:
			{
				auto& n = static_cast<VansGraphics::AnimGraphSplineIKNode&>(*result);
				n.m_SplineChainId = source.m_SplineChainId;
				for (const auto& point : source.m_ControlPoints) n.m_ControlPoints.push_back(ToNative(point));
				n.m_Settings.weight = source.m_SplineSettings.weight;
				n.m_Settings.rollDegrees = source.m_SplineSettings.rollDegrees;
				n.m_Settings.startTwistDegrees = source.m_SplineSettings.startTwistDegrees;
				n.m_Settings.endTwistDegrees = source.m_SplineSettings.endTwistDegrees;
				n.m_Settings.positionTolerance = source.m_SplineSettings.positionTolerance;
				n.m_WeightParameter = source.m_SplineWeightParameter;
				n.m_RollParameter = source.m_RollParameter;
				n.m_StartTwistParameter = source.m_StartTwistParameter;
				n.m_EndTwistParameter = source.m_EndTwistParameter;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::RotationDistribution:
				static_cast<VansGraphics::AnimGraphRotationDistributionNode&>(*result).m_RotationProfileId = source.m_RotationProfileId;
				break;
			case VansGraphics::VansAnimGraphNodeType::ChainIK:
			{
				auto& n = static_cast<VansGraphics::AnimGraphChainIKNode&>(*result);
				n.m_ChainIds = source.m_ChainIds;
				n.m_Settings.maxIterations = source.m_ChainSettings.maxIterations;
				n.m_Settings.positionTolerance = source.m_ChainSettings.positionTolerance;
				n.m_Settings.weight = source.m_ChainSettings.weight;
				n.m_Settings.commitClampedPose = source.m_ChainSettings.commitClampedPose;
				break;
			}
			case VansGraphics::VansAnimGraphNodeType::SaveCachedPose:
				static_cast<VansGraphics::AnimGraphSaveCachedPoseNode&>(*result).m_CacheName = source.m_CacheName;
				break;
			case VansGraphics::VansAnimGraphNodeType::UseCachedPose:
				static_cast<VansGraphics::AnimGraphUseCachedPoseNode&>(*result).m_CacheName = source.m_CacheName;
				break;
			case VansGraphics::VansAnimGraphNodeType::PoseSnapshot:
				static_cast<VansGraphics::AnimGraphPoseSnapshotNode&>(*result).m_SnapshotName = source.m_CacheName;
				break;
			case VansGraphics::VansAnimGraphNodeType::PoseHistoryBlend:
			{
				auto& n=static_cast<VansGraphics::AnimGraphPoseHistoryBlendNode&>(*result);
				n.m_RevisionParameter=source.m_HistoryRevisionParameter;n.m_AlphaParameter=source.m_HistoryAlphaParameter;n.m_ModeParameter=source.m_HistoryModeParameter;
				n.m_MaskIndexParameter=source.m_HistoryMaskIndexParameter;n.m_ActiveParameter=source.m_HistoryActiveParameter;
				n.m_OutputWeightParameter=source.m_HistoryOutputWeightParameter;n.m_RetainCurrentMaskWeights=source.m_HistoryRetainCurrentMaskWeights;
				n.m_HistorySnapshotName=source.m_HistorySnapshotName;n.m_HistorySnapshotParameter=source.m_HistorySnapshotParameter;
				n.m_UnionMaskCoverage=source.m_HistoryUnionCoverage;n.m_AlignRootChildren=source.m_HistoryAlignRootChildren;n.m_DampingSeconds=source.m_HistoryDampingSeconds;
				for(const auto& mask:source.m_HistoryMasks)n.m_Masks.push_back(ToNative(mask));n.m_DampingMask=ToNative(source.m_HistoryDampingMask);break;
			}
			case VansGraphics::VansAnimGraphNodeType::LayeredBlendPerBone:
			{
				auto& n = static_cast<VansGraphics::AnimGraphLayeredBlendPerBoneNode&>(*result);
				n.m_Mask = ToNative(source.m_LayerMask);
				n.m_BlendMode = BridgeEnum<VansGraphics::VansLayerBlendMode>(source.m_LayerBlendMode);
				n.m_CurveBlendMode = BridgeEnum<VansGraphics::VansLayerCurveMode>(source.m_LayerCurveMode);
				n.m_RotationSpace = BridgeEnum<VansGraphics::VansRotationBlendSpace>(source.m_LayerRotationSpace);
				n.m_LinearRotationBlend = source.m_LinearRotationBlend;
				n.m_WeightParameter = source.m_LayerWeightParameter;
				n.m_FixedWeight = source.m_LayerFixedWeight;
				n.m_UseWeightParameter = source.m_UseLayerWeightParameter;
				n.m_ApplyAdditiveInput = source.m_ApplyLayerAdditiveInput;
				n.m_MeshSpaceRotationOnly = source.m_MeshSpaceRotationOnly;
				break;
			}
			default: break;
			}
			return result;
		}

		std::unique_ptr<AnimationGraphDTO> ToDTO(const VansGraphics::VansAnimGraph& source)
		{
			auto result = std::make_unique<AnimationGraphDTO>();
			result->entryNodeId = source.GetEntryNodeId();
			result->outputNodeId = source.GetOutputNodeId();
			for (const auto& [id, node] : source.GetNodes())
			{
				auto converted = ToDTO(*node);
				if (converted)
				{
					result->nodes.emplace(id, std::move(converted));
					result->nextNodeId = std::max(result->nextNodeId, id + 1);
				}
			}
			for (const auto& link : source.GetLinks())
			{
				result->links.push_back({ link.linkId, link.fromNodeId, link.fromPinIndex, link.toNodeId, link.toPinIndex });
				result->nextLinkId = std::max(result->nextLinkId, link.linkId + 1);
			}
			return result;
		}

		std::unique_ptr<VansGraphics::VansAnimGraph> ToNative(
			const AnimationGraphDTO& source, std::string& error)
		{
			auto result = std::make_unique<VansGraphics::VansAnimGraph>();
			std::vector<int> nodeIds;
			nodeIds.reserve(source.nodes.size());
			for (const auto& [id, ignored] : source.nodes) nodeIds.push_back(id);
			std::sort(nodeIds.begin(), nodeIds.end());
			for (int id : nodeIds)
			{
				const auto& node = source.nodes.at(id);
				if (!node || node->m_NodeId != id || !result->AddNodeWithId(ToNative(*node), id))
				{
					error = "Animator DTO contains an invalid or duplicate node identity";
					return nullptr;
				}
			}
			std::vector<AnimGraphLinkDTO> links = source.links;
			std::sort(links.begin(), links.end(), [](const auto& a, const auto& b) { return a.linkId < b.linkId; });
			for (const auto& link : links)
			{
				if (!result->AddLinkWithId(link.linkId, link.fromNodeId, link.fromPinIndex,
					link.toNodeId, link.toPinIndex))
				{
					error = "Animator DTO contains an invalid or duplicate link identity";
					return nullptr;
				}
			}
			return result;
		}

		std::unique_ptr<AnimatorDocumentDTO> ToDTO(const VansGraphics::AnimatorAssetData& source)
		{
			auto result = std::make_unique<AnimatorDocumentDTO>();
			result->name = source.name;
			result->animationRigGuid = source.animationRigGuid;
			result->normalizeRootPose = source.normalizeRootPose;
			result->finalCompositionAfterProcedural = source.finalCompositionAfterProcedural;
			result->composeBeforeRetarget=source.composeBeforeRetarget;
			result->externalPoseTargetAllowsGraphSets = source.externalPoseTargetAllowsGraphSets;
			result->externalPoseLayerGraphSetId = source.externalPoseLayerGraphSetId;
			for (const auto& parameter : source.parameters)
			{
				AnimatorParameterDTO item;
				item.name = parameter.name; item.type = BridgeEnum<AnimatorParamType>(parameter.type);
				item.floatVal = parameter.floatVal; item.boolVal = parameter.boolVal; item.intVal = parameter.intVal;
				item.vec3Val = ToDTO(parameter.vec3Val); item.quatVal = ToDTO(parameter.quatVal);
				result->parameters.push_back(std::move(item));
			}
			for (const auto& clip : source.clipRefs)
				result->clipRefs.push_back({ clip.name, clip.assetGuid, clip.pathHint });
			for (const auto& graph : source.graphs)
			{
				AnimatorGraphDTO item;
				item.id = graph.id; item.name = graph.name;
				item.role = graph.role == VansGraphics::AnimatorGraphAsset::Role::Pose
					? AnimatorGraphRole::Pose
					: graph.role == VansGraphics::AnimatorGraphAsset::Role::TargetPostProcess
						? AnimatorGraphRole::TargetPostProcess : AnimatorGraphRole::FinalComposition;
				if (graph.graph) item.graph = ToDTO(*graph.graph);
				result->graphs.push_back(std::move(item));
			}
			for (const auto& layer : source.layers)
			{
				AnimationLayerDTO item;
				item.id = layer.id; item.name = layer.name;
				item.kind = BridgeEnum<VansAnimationLayerKind>(layer.kind);
				item.maskGuid = layer.maskGuid; item.maskPathHint = layer.maskPathHint;
				item.poseSourceLayerId = layer.poseSourceLayerId;
				item.slotId = layer.slotId;
				item.blendMode = BridgeEnum<VansLayerBlendMode>(layer.blendMode);
				item.rotationSpace = BridgeEnum<VansRotationBlendSpace>(layer.rotationSpace);
				item.linearRotationBlend = layer.linearRotationBlend;
				item.additiveReference = BridgeEnum<VansAdditiveReferenceMode>(layer.additiveReference);
				item.referenceClipName = layer.referenceClipName; item.referenceTime = layer.referenceTime;
				item.weightParameter = layer.weightParameter; item.fixedWeight = layer.fixedWeight;
				item.useWeightParameter = layer.useWeightParameter; item.weightSmoothingTime = layer.weightSmoothingTime;
				item.weightCurve = layer.weightCurve; item.weightCurveDefault = layer.weightCurveDefault;
				item.weightCurveSourceLayerId = layer.weightCurveSourceLayerId;
				item.activationBlendInSeconds = layer.activationBlendInSeconds;
				item.activationBlendOutSeconds = layer.activationBlendOutSeconds;
				item.activationCurve = BridgeEnum<VansLayerActivationCurve>(layer.activationCurve);
				item.restartOnActivation = layer.restartOnActivation;
				item.dynamicAdditive = layer.dynamicAdditive;
				item.dynamicAdditiveWeight = layer.dynamicAdditiveWeight;
				item.dynamicAdditiveBaseLayerId = layer.dynamicAdditiveBaseLayerId;
				item.dynamicAdditiveReferenceLayerId = layer.dynamicAdditiveReferenceLayerId;
				item.dynamicAdditiveWeightParameter = layer.dynamicAdditiveWeightParameter;
				item.dynamicAdditiveRotationSpace = BridgeEnum<VansRotationBlendSpace>(layer.dynamicAdditiveRotationSpace);
				item.inertializationHalfLife = layer.inertializationHalfLife;
				item.inertializationMaxDuration = layer.inertializationMaxDuration;
				item.rootMotion = BridgeEnum<VansLayerRootMotionMode>(layer.rootMotion);
				item.curves = BridgeEnum<VansLayerCurveMode>(layer.curves);
				item.events = BridgeEnum<VansLayerEventMode>(layer.events);
				item.nodeTracks = BridgeEnum<VansLayerNodeTrackMode>(layer.nodeTracks);
				item.sync = BridgeEnum<VansLayerSyncMode>(layer.sync); item.syncLeaderLayerId = layer.syncLeaderLayerId;
				item.eventWeightThreshold = layer.eventWeightThreshold;
				item.updateWhenWeightIsZero = layer.updateWhenWeightIsZero;
				result->layers.push_back(std::move(item));
			}
			for (const auto& graphSet : source.graphSets)
			{
				AnimationGraphSetDTO item;
				item.id = graphSet.id; item.name = graphSet.name;
				item.characterMotionGraphId = graphSet.characterMotionGraphId;
				for (const auto& binding : graphSet.bindings)
					item.bindings.push_back({ binding.layerId, binding.graphId, binding.enabled });
				result->graphSets.push_back(std::move(item));
			}
			result->defaultGraphSetId = source.defaultGraphSetId;
			result->defaultGraphSetTransition.duration = source.defaultGraphSetTransition.duration;
			result->defaultGraphSetTransition.curve = BridgeEnum<VansGraphSetBlendCurve>(source.defaultGraphSetTransition.curve);
			result->defaultGraphSetTransition.phase = BridgeEnum<VansGraphSetPhasePolicy>(source.defaultGraphSetTransition.phase);
			result->defaultGraphSetTransition.events = BridgeEnum<VansGraphSetEventPolicy>(source.defaultGraphSetTransition.events);
			result->defaultGraphSetTransition.rootMotion = BridgeEnum<VansGraphSetRootMotionPolicy>(source.defaultGraphSetTransition.rootMotion);
			result->defaultGraphSetTransition.interruption = BridgeEnum<VansGraphSetInterruptionPolicy>(source.defaultGraphSetTransition.interruption);
			result->defaultGraphSetTransition.requireStateMatch = source.defaultGraphSetTransition.requireStateMatch;
			for (const auto& rule : source.graphSetTransitionRules)
			{
				GraphSetTransitionRuleDTO item;
				item.fromGraphSetId = rule.fromGraphSetId; item.toGraphSetId = rule.toGraphSetId;
				item.policy.duration = rule.policy.duration;
				item.policy.curve = BridgeEnum<VansGraphSetBlendCurve>(rule.policy.curve);
				item.policy.phase = BridgeEnum<VansGraphSetPhasePolicy>(rule.policy.phase);
				item.policy.events = BridgeEnum<VansGraphSetEventPolicy>(rule.policy.events);
				item.policy.rootMotion = BridgeEnum<VansGraphSetRootMotionPolicy>(rule.policy.rootMotion);
				item.policy.interruption = BridgeEnum<VansGraphSetInterruptionPolicy>(rule.policy.interruption);
				item.policy.requireStateMatch = rule.policy.requireStateMatch;
				result->graphSetTransitionRules.push_back(std::move(item));
			}
			for (const auto& slot : source.slots)
			{
				AnimationSlotDTO item;
				item.id = slot.id; item.name = slot.name; item.layerId = slot.layerId; item.group = slot.group;
				item.concurrency = BridgeEnum<VansSlotConcurrency>(slot.concurrency); item.maxQueueDepth = slot.maxQueueDepth;
				item.defaultBlendIn = slot.defaultBlendIn; item.defaultBlendOut = slot.defaultBlendOut; item.interruptible = slot.interruptible;
				result->slots.push_back(std::move(item));
			}
			result->editor.previewModelGuid = source.editor.previewModelGuid;
			result->editor.previewModelPathHint = source.editor.previewModelPathHint;
			return result;
		}

		bool ToNative(const AnimatorDocumentDTO& source, VansGraphics::AnimatorAssetData& result,
			std::string& error)
		{
			result.name = source.name;
			result.animationRigGuid = source.animationRigGuid;
			result.normalizeRootPose = source.normalizeRootPose;
			result.finalCompositionAfterProcedural = source.finalCompositionAfterProcedural;
			result.composeBeforeRetarget=source.composeBeforeRetarget;
			result.externalPoseTargetAllowsGraphSets = source.externalPoseTargetAllowsGraphSets;
			result.externalPoseLayerGraphSetId = source.externalPoseLayerGraphSetId;
			for (const auto& parameter : source.parameters)
			{
				VansGraphics::AnimatorParameter item;
				item.name = parameter.name; item.type = BridgeEnum<VansGraphics::AnimatorParamType>(parameter.type);
				item.floatVal = parameter.floatVal; item.boolVal = parameter.boolVal; item.intVal = parameter.intVal;
				item.vec3Val = ToNative(parameter.vec3Val); item.quatVal = ToNative(parameter.quatVal);
				result.parameters.push_back(std::move(item));
			}
			for (const auto& clip : source.clipRefs)
				result.clipRefs.push_back({ clip.name, clip.assetGuid, clip.pathHint });
			for (const auto& graph : source.graphs)
			{
				if (!graph.graph) { error = "Animator DTO graph is null"; return false; }
				VansGraphics::AnimatorGraphAsset item;
				item.id = graph.id; item.name = graph.name;
				item.role = graph.role == AnimatorGraphRole::Pose
					? VansGraphics::AnimatorGraphAsset::Role::Pose
					: graph.role == AnimatorGraphRole::TargetPostProcess
						? VansGraphics::AnimatorGraphAsset::Role::TargetPostProcess
						: VansGraphics::AnimatorGraphAsset::Role::FinalComposition;
				item.graph = ToNative(*graph.graph, error);
				if (!item.graph) return false;
				result.graphs.push_back(std::move(item));
			}
			for (const auto& layer : source.layers)
			{
				VansGraphics::VansAnimationLayerDefinition item;
				item.id = layer.id; item.name = layer.name;
				item.kind = BridgeEnum<VansGraphics::VansAnimationLayerKind>(layer.kind);
				item.maskGuid = layer.maskGuid; item.maskPathHint = layer.maskPathHint;
				item.poseSourceLayerId = layer.poseSourceLayerId;
				item.slotId = layer.slotId;
				item.blendMode = BridgeEnum<VansGraphics::VansLayerBlendMode>(layer.blendMode);
				item.rotationSpace = BridgeEnum<VansGraphics::VansRotationBlendSpace>(layer.rotationSpace);
				item.linearRotationBlend = layer.linearRotationBlend;
				item.additiveReference = BridgeEnum<VansGraphics::VansAdditiveReferenceMode>(layer.additiveReference);
				item.referenceClipName = layer.referenceClipName; item.referenceTime = layer.referenceTime;
				item.weightParameter = layer.weightParameter; item.fixedWeight = layer.fixedWeight;
				item.useWeightParameter = layer.useWeightParameter; item.weightSmoothingTime = layer.weightSmoothingTime;
				item.weightCurve = layer.weightCurve; item.weightCurveDefault = layer.weightCurveDefault;
				item.weightCurveSourceLayerId = layer.weightCurveSourceLayerId;
				item.activationBlendInSeconds = layer.activationBlendInSeconds;
				item.activationBlendOutSeconds = layer.activationBlendOutSeconds;
				item.activationCurve = BridgeEnum<VansGraphics::VansLayerActivationCurve>(layer.activationCurve);
				item.restartOnActivation = layer.restartOnActivation;
				item.dynamicAdditive = layer.dynamicAdditive;
				item.dynamicAdditiveWeight = layer.dynamicAdditiveWeight;
				item.dynamicAdditiveBaseLayerId = layer.dynamicAdditiveBaseLayerId;
				item.dynamicAdditiveReferenceLayerId = layer.dynamicAdditiveReferenceLayerId;
				item.dynamicAdditiveWeightParameter = layer.dynamicAdditiveWeightParameter;
				item.dynamicAdditiveRotationSpace = BridgeEnum<VansGraphics::VansRotationBlendSpace>(layer.dynamicAdditiveRotationSpace);
				item.inertializationHalfLife = layer.inertializationHalfLife;
				item.inertializationMaxDuration = layer.inertializationMaxDuration;
				item.rootMotion = BridgeEnum<VansGraphics::VansLayerRootMotionMode>(layer.rootMotion);
				item.curves = BridgeEnum<VansGraphics::VansLayerCurveMode>(layer.curves);
				item.events = BridgeEnum<VansGraphics::VansLayerEventMode>(layer.events);
				item.nodeTracks = BridgeEnum<VansGraphics::VansLayerNodeTrackMode>(layer.nodeTracks);
				item.sync = BridgeEnum<VansGraphics::VansLayerSyncMode>(layer.sync); item.syncLeaderLayerId = layer.syncLeaderLayerId;
				item.eventWeightThreshold = layer.eventWeightThreshold;
				item.updateWhenWeightIsZero = layer.updateWhenWeightIsZero;
				result.layers.push_back(std::move(item));
			}
			for (const auto& graphSet : source.graphSets)
			{
				VansGraphics::VansAnimationGraphSetDefinition item;
				item.id = graphSet.id; item.name = graphSet.name;
				item.characterMotionGraphId = graphSet.characterMotionGraphId;
				for (const auto& binding : graphSet.bindings)
					item.bindings.push_back({ binding.layerId, binding.graphId, binding.enabled });
				result.graphSets.push_back(std::move(item));
			}
			result.defaultGraphSetId = source.defaultGraphSetId;
			result.defaultGraphSetTransition.duration = source.defaultGraphSetTransition.duration;
			result.defaultGraphSetTransition.curve = BridgeEnum<VansGraphics::VansGraphSetBlendCurve>(source.defaultGraphSetTransition.curve);
			result.defaultGraphSetTransition.phase = BridgeEnum<VansGraphics::VansGraphSetPhasePolicy>(source.defaultGraphSetTransition.phase);
			result.defaultGraphSetTransition.events = BridgeEnum<VansGraphics::VansGraphSetEventPolicy>(source.defaultGraphSetTransition.events);
			result.defaultGraphSetTransition.rootMotion = BridgeEnum<VansGraphics::VansGraphSetRootMotionPolicy>(source.defaultGraphSetTransition.rootMotion);
			result.defaultGraphSetTransition.interruption = BridgeEnum<VansGraphics::VansGraphSetInterruptionPolicy>(source.defaultGraphSetTransition.interruption);
			result.defaultGraphSetTransition.requireStateMatch = source.defaultGraphSetTransition.requireStateMatch;
			for (const auto& rule : source.graphSetTransitionRules)
			{
				VansGraphics::VansGraphSetTransitionRule item;
				item.fromGraphSetId = rule.fromGraphSetId; item.toGraphSetId = rule.toGraphSetId;
				item.policy.duration = rule.policy.duration;
				item.policy.curve = BridgeEnum<VansGraphics::VansGraphSetBlendCurve>(rule.policy.curve);
				item.policy.phase = BridgeEnum<VansGraphics::VansGraphSetPhasePolicy>(rule.policy.phase);
				item.policy.events = BridgeEnum<VansGraphics::VansGraphSetEventPolicy>(rule.policy.events);
				item.policy.rootMotion = BridgeEnum<VansGraphics::VansGraphSetRootMotionPolicy>(rule.policy.rootMotion);
				item.policy.interruption = BridgeEnum<VansGraphics::VansGraphSetInterruptionPolicy>(rule.policy.interruption);
				item.policy.requireStateMatch = rule.policy.requireStateMatch;
				result.graphSetTransitionRules.push_back(std::move(item));
			}
			for (const auto& slot : source.slots)
			{
				VansGraphics::VansAnimationSlotDefinition item;
				item.id = slot.id; item.name = slot.name; item.layerId = slot.layerId; item.group = slot.group;
				item.concurrency = BridgeEnum<VansGraphics::VansSlotConcurrency>(slot.concurrency); item.maxQueueDepth = slot.maxQueueDepth;
				item.defaultBlendIn = slot.defaultBlendIn; item.defaultBlendOut = slot.defaultBlendOut; item.interruptible = slot.interruptible;
				result.slots.push_back(std::move(item));
			}
			result.editor.previewModelGuid = source.editor.previewModelGuid;
			result.editor.previewModelPathHint = source.editor.previewModelPathHint;
			return true;
		}

		VansBoneMaskDocumentDTO ToDTO(const VansGraphics::VansBoneMaskAsset& source)
		{
			VansBoneMaskDocumentDTO result;
			result.id = source.id; result.name = source.name;
			result.previewSkeletonGuid = source.previewSkeletonGuid;
			result.previewSkeletonPathHint = source.previewSkeletonPathHint;
			result.defaultWeight = source.defaultWeight;
			for (const auto& rule : source.branchRules)
				result.branchRules.push_back({ rule.id, BridgeEnum<VansBoneMaskRuleModeDTO>(rule.mode),
					rule.rootBone, rule.includeDescendants, rule.maxDepth, rule.rootWeight,
					rule.endWeight, BridgeEnum<VansBoneMaskFalloffDTO>(rule.falloff) });
			result.explicitWeights = source.explicitWeights;
			for(const auto& [bone,channels]:source.explicitChannelWeights)result.explicitChannelWeights[bone]={channels.x,channels.y,channels.z};
			result.editorExpandedBones = source.editorExpandedBones;
			return result;
		}

		VansGraphics::VansBoneMaskAsset ToNative(const VansBoneMaskDocumentDTO& source)
		{
			VansGraphics::VansBoneMaskAsset result;
			result.id = source.id; result.name = source.name;
			result.previewSkeletonGuid = source.previewSkeletonGuid;
			result.previewSkeletonPathHint = source.previewSkeletonPathHint;
			result.defaultWeight = source.defaultWeight;
			for (const auto& rule : source.branchRules)
				result.branchRules.push_back({ rule.id, BridgeEnum<VansGraphics::VansBoneMaskRuleMode>(rule.mode),
					rule.rootBone, rule.includeDescendants, rule.maxDepth, rule.rootWeight,
					rule.endWeight, BridgeEnum<VansGraphics::VansBoneMaskFalloff>(rule.falloff) });
			result.explicitWeights = source.explicitWeights;
			for(const auto& [bone,channels]:source.explicitChannelWeights)result.explicitChannelWeights[bone]={channels[0],channels[1],channels[2]};
			result.editorExpandedBones = source.editorExpandedBones;
			return result;
		}

		AnimationRigDocumentDTO ToDTO(const VansGraphics::VansAnimationRigAsset& source)
		{
			AnimationRigDocumentDTO result;
			result.name = source.name;
			result.skeletonGuid = source.skeletonGuid;
			result.modelForward = { source.modelForward.x, source.modelForward.y, source.modelForward.z };
			result.modelUp = { source.modelUp.x, source.modelUp.y, source.modelUp.z };
			result.semanticBones.assign(source.semanticBones.begin(), source.semanticBones.end());
			std::sort(result.semanticBones.begin(), result.semanticBones.end(),
				[](const auto& left, const auto& right) { return left.first < right.first; });
			for (const auto& bone : source.virtualBones)
				result.virtualBones.push_back({ bone.name, bone.sourceBone, bone.targetBone });
			for (const auto& socket : source.sockets)
			{
				AnimationRigSocketDTO item;
				item.guid = socket.guid;
				item.name = socket.name;
				item.boneGuid = socket.boneGuid;
				item.positionLocal = { socket.positionLocal.x, socket.positionLocal.y, socket.positionLocal.z };
				item.rotationLocal = { socket.rotationLocal.x, socket.rotationLocal.y,
					socket.rotationLocal.z, socket.rotationLocal.w };
				item.scaleLocal = { socket.scaleLocal.x, socket.scaleLocal.y, socket.scaleLocal.z };
				result.sockets.push_back(std::move(item));
			}
			for (const auto& profile : source.attachmentProfiles)
			{
				AnimationRigAttachmentProfileDTO item;
				item.modelGuid = profile.modelGuid;
				item.parentKind = BridgeEnum<AnimationRigAttachmentParentKind>(profile.parentKind);
				item.anchorGuid = profile.anchorGuid;
				item.positionLocal = { profile.positionLocal.x, profile.positionLocal.y,
					profile.positionLocal.z };
				item.rotationLocal = { profile.rotationLocal.x, profile.rotationLocal.y,
					profile.rotationLocal.z, profile.rotationLocal.w };
				item.scaleLocal = { profile.scaleLocal.x, profile.scaleLocal.y,
					profile.scaleLocal.z };
				result.attachmentProfiles.push_back(std::move(item));
			}
			for (const auto& goal : source.goals)
				result.goals.push_back({ goal.id, goal.effectorBone });
			for (const auto& chain : source.chains)
			{
				AnimationRigChainDTO item;
				item.id = chain.id;
				item.solver = BridgeEnum<AnimationRigSolverKind>(chain.solver);
				item.bones = chain.bones;
				item.goal = chain.goal;
				item.poleAxisLocal = { chain.poleAxisLocal.x, chain.poleAxisLocal.y, chain.poleAxisLocal.z };
				item.softReachStartRatio = chain.softReachStartRatio;
				item.maxStretchScale = chain.maxStretchScale;
				item.weights = chain.weights;
				item.solveWeights = chain.solveWeights;
				item.maxStepDegrees = chain.maxStepDegrees;
				item.forwardAxisLocal = { chain.forwardAxisLocal.x, chain.forwardAxisLocal.y, chain.forwardAxisLocal.z };
				item.upAxisLocal = { chain.upAxisLocal.x, chain.upAxisLocal.y, chain.upAxisLocal.z };
				result.chains.push_back(std::move(item));
			}
			for (const auto& limit : source.jointLimits)
			{
				AnimationRigJointLimitDTO item;
				item.bone = limit.bone;
				item.kind = BridgeEnum<AnimationRigJointLimitKind>(limit.kind);
				item.axisLocal = { limit.axisLocal.x, limit.axisLocal.y, limit.axisLocal.z };
				item.swingReferenceAxisLocal = { limit.swingReferenceAxisLocal.x,
					limit.swingReferenceAxisLocal.y, limit.swingReferenceAxisLocal.z };
				item.minDegrees = limit.minDegrees;
				item.maxDegrees = limit.maxDegrees;
				item.swingLimitDegrees = { limit.swingLimitDegrees.x, limit.swingLimitDegrees.y };
				result.jointLimits.push_back(std::move(item));
			}
			for (const auto& chain : source.splineChains)
				result.splineChains.push_back({chain.id, chain.bones,
					{chain.rootUpAxisLocal.x, chain.rootUpAxisLocal.y, chain.rootUpAxisLocal.z}});
			for (const auto& profile : source.rotationDistributions)
			{
				AnimationRigRotationDistributionDTO item;
				item.id = profile.id;
				item.goal = profile.goal;
				item.baseBone = profile.baseBone;
				item.baseFraction = profile.baseFraction;
				for (const auto& recipient : profile.recipients)
					item.recipients.push_back({recipient.bone, recipient.fraction});
				result.rotationDistributions.push_back(std::move(item));
			}
			for (const auto& contact : source.contacts)
			{
				AnimationRigContactDTO item;
				item.id = contact.id;
				item.chain = contact.chain;
				item.footBone = contact.footBone;
				item.ballBone = contact.ballBone;
				item.soleForwardLocal = { contact.soleForwardLocal.x, contact.soleForwardLocal.y, contact.soleForwardLocal.z };
				item.soleNormalLocal = { contact.soleNormalLocal.x, contact.soleNormalLocal.y, contact.soleNormalLocal.z };
				for (const auto& sample : contact.soleSamplesLocal)
					item.soleSamplesLocal.push_back({ sample.id,
						{ sample.positionLocal.x, sample.positionLocal.y, sample.positionLocal.z } });
				item.heelPivotLocal = { contact.heelPivotLocal.x, contact.heelPivotLocal.y, contact.heelPivotLocal.z };
				item.ballPivotLocal = { contact.ballPivotLocal.x, contact.ballPivotLocal.y, contact.ballPivotLocal.z };
				item.anklePivotLocal = { contact.anklePivotLocal.x, contact.anklePivotLocal.y, contact.anklePivotLocal.z };
				item.sweepRadius = contact.sweepRadius;
				result.contacts.push_back(std::move(item));
			}
			return result;
		}

		VansGraphics::VansAnimationRigAsset ToNative(const AnimationRigDocumentDTO& source)
		{
			VansGraphics::VansAnimationRigAsset result;
			result.name = source.name;
			result.skeletonGuid = source.skeletonGuid;
			result.modelForward = { source.modelForward.x, source.modelForward.y, source.modelForward.z };
			result.modelUp = { source.modelUp.x, source.modelUp.y, source.modelUp.z };
			for (const auto& semantic : source.semanticBones)
				result.semanticBones.emplace(semantic.first, semantic.second);
			for (const auto& bone : source.virtualBones)
				result.virtualBones.push_back({ bone.name, bone.sourceBone, bone.targetBone });
			for (const auto& socket : source.sockets)
			{
				VansGraphics::VansRigSocketDefinition item;
				item.guid = socket.guid;
				item.name = socket.name;
				item.boneGuid = socket.boneGuid;
				item.positionLocal = { socket.positionLocal.x, socket.positionLocal.y, socket.positionLocal.z };
				item.rotationLocal = { socket.rotationLocal.w, socket.rotationLocal.x,
					socket.rotationLocal.y, socket.rotationLocal.z };
				item.scaleLocal = { socket.scaleLocal.x, socket.scaleLocal.y, socket.scaleLocal.z };
				result.sockets.push_back(std::move(item));
			}
			for (const auto& profile : source.attachmentProfiles)
			{
				VansGraphics::VansRigAttachmentProfileDefinition item;
				item.modelGuid = profile.modelGuid;
				item.parentKind = BridgeEnum<VansGraphics::VansRigAttachmentParentKind>(
					profile.parentKind);
				item.anchorGuid = profile.anchorGuid;
				item.positionLocal = { profile.positionLocal.x, profile.positionLocal.y,
					profile.positionLocal.z };
				item.rotationLocal = { profile.rotationLocal.w, profile.rotationLocal.x,
					profile.rotationLocal.y, profile.rotationLocal.z };
				item.scaleLocal = { profile.scaleLocal.x, profile.scaleLocal.y,
					profile.scaleLocal.z };
				result.attachmentProfiles.push_back(std::move(item));
			}
			for (const auto& goal : source.goals)
				result.goals.push_back({ goal.id, goal.effectorBone });
			for (const auto& chain : source.chains)
			{
				VansGraphics::VansRigChainDefinition item;
				item.id = chain.id;
				item.solver = BridgeEnum<VansGraphics::VansRigSolverKind>(chain.solver);
				item.bones = chain.bones;
				item.goal = chain.goal;
				item.poleAxisLocal = { chain.poleAxisLocal.x, chain.poleAxisLocal.y, chain.poleAxisLocal.z };
				item.softReachStartRatio = chain.softReachStartRatio;
				item.maxStretchScale = chain.maxStretchScale;
				item.weights = chain.weights;
				item.solveWeights = chain.solveWeights;
				item.maxStepDegrees = chain.maxStepDegrees;
				item.forwardAxisLocal = { chain.forwardAxisLocal.x, chain.forwardAxisLocal.y, chain.forwardAxisLocal.z };
				item.upAxisLocal = { chain.upAxisLocal.x, chain.upAxisLocal.y, chain.upAxisLocal.z };
				result.chains.push_back(std::move(item));
			}
			for (const auto& limit : source.jointLimits)
			{
				VansGraphics::VansRigJointLimitDefinition item;
				item.bone = limit.bone;
				item.kind = BridgeEnum<VansGraphics::VansJointLimitKind>(limit.kind);
				item.axisLocal = { limit.axisLocal.x, limit.axisLocal.y, limit.axisLocal.z };
				item.swingReferenceAxisLocal = { limit.swingReferenceAxisLocal.x,
					limit.swingReferenceAxisLocal.y, limit.swingReferenceAxisLocal.z };
				item.minDegrees = limit.minDegrees;
				item.maxDegrees = limit.maxDegrees;
				item.swingLimitDegrees = { limit.swingLimitDegrees.x, limit.swingLimitDegrees.y };
				result.jointLimits.push_back(std::move(item));
			}
			for (const auto& chain : source.splineChains)
				result.splineChains.push_back({chain.id, chain.bones,
					{chain.rootUpAxisLocal.x, chain.rootUpAxisLocal.y, chain.rootUpAxisLocal.z}});
			for (const auto& profile : source.rotationDistributions)
			{
				VansGraphics::VansRigRotationDistributionDefinition item;
				item.id = profile.id;
				item.goal = profile.goal;
				item.baseBone = profile.baseBone;
				item.baseFraction = profile.baseFraction;
				for (const auto& recipient : profile.recipients)
					item.recipients.push_back({recipient.bone, recipient.fraction});
				result.rotationDistributions.push_back(std::move(item));
			}
			for (const auto& contact : source.contacts)
			{
				VansGraphics::VansRigContactDefinition item;
				item.id = contact.id;
				item.chain = contact.chain;
				item.footBone = contact.footBone;
				item.ballBone = contact.ballBone;
				item.soleForwardLocal = { contact.soleForwardLocal.x, contact.soleForwardLocal.y, contact.soleForwardLocal.z };
				item.soleNormalLocal = { contact.soleNormalLocal.x, contact.soleNormalLocal.y, contact.soleNormalLocal.z };
				for (const auto& sample : contact.soleSamplesLocal)
					item.soleSamplesLocal.push_back({ sample.id,
						{ sample.positionLocal.x, sample.positionLocal.y, sample.positionLocal.z } });
				item.heelPivotLocal = { contact.heelPivotLocal.x, contact.heelPivotLocal.y, contact.heelPivotLocal.z };
				item.ballPivotLocal = { contact.ballPivotLocal.x, contact.ballPivotLocal.y, contact.ballPivotLocal.z };
				item.anklePivotLocal = { contact.anklePivotLocal.x, contact.anklePivotLocal.y, contact.anklePivotLocal.z };
				item.sweepRadius = contact.sweepRadius;
				result.contacts.push_back(std::move(item));
			}
			return result;
		}

	}

	AnimatorDocumentDecodeResult AnimationAuthoringBridge::DecodeAnimator(const std::string& canonicalJson)
	{
		AnimatorDocumentDecodeResult result;
		try
		{
			const auto root = nlohmann::json::parse(canonicalJson);
			VansGraphics::AnimatorAssetData native;
			if (!VansGraphics::VansAnimatorIO::DeserializeFromJsonObject(root, native, result.message))
				return result;
			result.document = ToDTO(native);
			result.success = static_cast<bool>(result.document);
		}
		catch (const std::exception& exception) { result.message = exception.what(); }
		return result;
	}

	AnimatorDocumentEncodeResult AnimationAuthoringBridge::EncodeAnimator(const AnimatorDocumentDTO& document)
	{
		AnimatorDocumentEncodeResult result;
		VansGraphics::AnimatorAssetData native;
		if (!ToNative(document, native, result.message)) return result;
		nlohmann::json root;
		if (!VansGraphics::VansAnimatorIO::SerializeToJsonObject(native, root, result.message)) return result;
		result.canonicalJson = root.dump(4);
		result.success = true;
		return result;
	}

	BoneMaskDocumentDecodeResult AnimationAuthoringBridge::DecodeBoneMask(const std::string& canonicalJson)
	{
		BoneMaskDocumentDecodeResult result;
		try
		{
			const auto root = nlohmann::json::parse(canonicalJson);
			VansGraphics::VansBoneMaskAsset native;
			if (!VansGraphics::VansBoneMaskStorage::DeserializeFromJsonObject(root, native, result.message))
				return result;
			result.document = ToDTO(native);
			result.success = true;
		}
		catch (const std::exception& exception) { result.message = exception.what(); }
		return result;
	}

	BoneMaskDocumentEncodeResult AnimationAuthoringBridge::EncodeBoneMask(const VansBoneMaskDocumentDTO& document)
	{
		BoneMaskDocumentEncodeResult result;
		nlohmann::json root;
		if (!VansGraphics::VansBoneMaskStorage::SerializeToJsonObject(ToNative(document), root, result.message))
			return result;
		result.canonicalJson = root.dump(4);
		result.success = true;
		return result;
	}

	AnimationRigDocumentDecodeResult AnimationAuthoringBridge::DecodeAnimationRig(
		const std::string& canonicalJson)
	{
		AnimationRigDocumentDecodeResult result;
		try
		{
			const auto root = nlohmann::json::parse(canonicalJson);
			VansGraphics::VansAnimationRigAsset native;
			if (!VansGraphics::VansAnimationRigStorage::DeserializeFromJsonObject(
				root, native, result.message))
				return result;
			result.document = ToDTO(native);
			result.success = true;
		}
		catch (const std::exception& exception) { result.message = exception.what(); }
		return result;
	}

	AnimationRigDocumentEncodeResult AnimationAuthoringBridge::EncodeAnimationRig(
		const AnimationRigDocumentDTO& document)
	{
		AnimationRigDocumentEncodeResult result;
		nlohmann::json root;
		if (!VansGraphics::VansAnimationRigStorage::SerializeToJsonObject(
			ToNative(document), root, result.message))
			return result;
		result.canonicalJson = root.dump(4);
		result.success = true;
		return result;
	}

	BoneMaskCompileResult AnimationAuthoringBridge::CompileBoneMask(
		const VansBoneMaskDocumentDTO& document, const AssetSkeletonSnapshot& snapshot)
	{
		BoneMaskCompileResult result;
		if (!snapshot.available || snapshot.bones.empty())
		{
			result.message = snapshot.error.empty() ? "Preview skeleton is unavailable" : snapshot.error;
			return result;
		}
		VansGraphics::Skeleton skeleton;
		skeleton.sourceSkeletonGuid = snapshot.assetGuid;
		skeleton.bones.resize(snapshot.bones.size());
		for (std::size_t index = 0; index < snapshot.bones.size(); ++index)
		{
			const auto& source = snapshot.bones[index];
			auto& bone = skeleton.bones[index];
			bone.name = source.name;
			bone.guid = source.guid;
			bone.canonicalPath = source.canonicalPath;
			bone.parentIndex = source.parentIndex;
		}
		for (std::size_t index = 0; index < skeleton.bones.size(); ++index)
		{
			const int parent = skeleton.bones[index].parentIndex;
			if (parent >= 0 && parent < static_cast<int>(skeleton.bones.size()))
				skeleton.bones[static_cast<std::size_t>(parent)].children.push_back(static_cast<int>(index));
		}
		skeleton.BuildTopologicalOrder();
		skeleton.RebuildIdentityMapsAndSignature();
		const auto compiled = VansGraphics::VansBoneMaskCompiler::Compile(ToNative(document), skeleton);
		result.valid = compiled.valid; result.allZero = compiled.allZero; result.allOne = compiled.allOne;
		result.rootWeight = compiled.rootWeight; result.weights = compiled.weights; result.activeBones = compiled.activeBones;
		result.channelWeights.reserve(compiled.channelWeights.size());
		for (const auto& weights : compiled.channelWeights)
			result.channelWeights.push_back({ weights.x, weights.y, weights.z });
		for (const auto& diagnostic : compiled.diagnostics)
			result.diagnostics.push_back({ BridgeEnum<VansBoneMaskDiagnosticSeverityDTO>(diagnostic.severity),
				diagnostic.ruleId, diagnostic.message });
		if (!result.valid) result.message = "Bone mask compilation failed";
		return result;
	}

	bool AnimationAuthoringBridge::EncodeNewAnimator(const std::string& name, const std::string& rigGuid,
		VansSerializedValue& source, std::string& error)
	{
		using namespace VansGraphics;
		AnimatorAssetData asset;
		asset.name = name;
		asset.animationRigGuid = rigGuid;

		AnimatorGraphAsset graph;
		graph.id = VansAssetGuid::New().ToString();
		graph.name = "Base Graph";
		graph.role = AnimatorGraphAsset::Role::Pose;
		graph.graph = std::make_unique<VansAnimGraph>();
		const int entry = graph.graph->AddNode(VansAnimGraph::CreateNodeByType(VansAnimGraphNodeType::Entry));
		const int output = graph.graph->AddNode(VansAnimGraph::CreateNodeByType(VansAnimGraphNodeType::Output));
		graph.graph->GetNode(entry)->m_EditorLayout.x = 40.0f;
		graph.graph->GetNode(output)->m_EditorLayout.x = 360.0f;
		graph.graph->AddLink(entry, 0, output, 0);
		asset.graphs.push_back(std::move(graph));

		VansAnimationLayerDefinition base;
		base.id = VansAssetGuid::New().ToString();
		base.name = "Base";
		base.kind = VansGraphics::VansAnimationLayerKind::Base;
		asset.layers.push_back(std::move(base));

		VansAnimationGraphSetDefinition graphSet;
		graphSet.id = VansAssetGuid::New().ToString();
		graphSet.name = "Default";
		graphSet.bindings.push_back({asset.layers.front().id, asset.graphs.front().id, true});
		asset.defaultGraphSetId = graphSet.id;
		asset.graphSets.push_back(std::move(graphSet));

		nlohmann::json encoded;
		if (!VansAnimatorIO::SerializeToJsonObject(asset, encoded, error))
			return false;
		source = DecodeSerializedValueJson(encoded);
		return true;
	}

	bool AnimationAuthoringBridge::EncodeNewBoneMask(const std::string& name,
		VansSerializedValue& source, std::string& error)
	{
		VansGraphics::VansBoneMaskAsset asset;
		asset.id = VansAssetGuid::New().ToString();
		asset.name = name;
		nlohmann::json encoded;
		if (!VansGraphics::VansBoneMaskStorage::SerializeToJsonObject(asset, encoded, error))
			return false;
		source = DecodeSerializedValueJson(encoded);
		return true;
	}
}
