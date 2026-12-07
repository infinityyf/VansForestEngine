#include "VansAnimGraph.h"
#include "Storage/VansBoneMaskStorage.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace VansGraphics
{
	// ═════════════════════════════════════════════════════════════
	//  JSON 序列化
	// ═════════════════════════════════════════════════════════════

	// CompareOp 序列化辅助
	static const char* CompareOpToString(CompareOp op)
	{
		switch (op)
		{
		case CompareOp::Greater:      return ">";
		case CompareOp::Less:         return "<";
		case CompareOp::Equal:        return "==";
		case CompareOp::NotEqual:     return "!=";
		case CompareOp::GreaterEqual: return ">=";
		case CompareOp::LessEqual:    return "<=";
		case CompareOp::AbsGreaterEqual: return "abs>=";
		case CompareOp::AbsLess:          return "abs<";
		}
		return "==";
	}

	static CompareOp StringToCompareOp(const std::string& s)
	{
		if (s == ">")  return CompareOp::Greater;
		if (s == "<")  return CompareOp::Less;
		if (s == "==") return CompareOp::Equal;
		if (s == "!=") return CompareOp::NotEqual;
		if (s == ">=") return CompareOp::GreaterEqual;
		if (s == "<=") return CompareOp::LessEqual;
		if (s == "abs>=") return CompareOp::AbsGreaterEqual;
		if (s == "abs<") return CompareOp::AbsLess;
		return CompareOp::Equal;
	}

	// 序列化单个节点的特有属性
	static const char* GoalSourceToString(VansGraphGoalSource source)
	{
		switch (source)
		{
		case VansGraphGoalSource::Binding: return "binding";
		case VansGraphGoalSource::Parameters: return "parameters";
		case VansGraphGoalSource::Fixed: return "fixed";
		case VansGraphGoalSource::PoseBone: return "poseBone";
		}
		throw std::invalid_argument("Invalid procedural Goal source enum");
	}

	static VansGraphGoalSource StringToGoalSource(const std::string& source)
	{
		if (source == "binding") return VansGraphGoalSource::Binding;
		if (source == "parameters") return VansGraphGoalSource::Parameters;
		if (source == "fixed") return VansGraphGoalSource::Fixed;
		if (source == "poseBone") return VansGraphGoalSource::PoseBone;
		throw std::invalid_argument("Unknown procedural goal source: " + source);
	}

	static void RequireOnlyFields(const nlohmann::json& value,
		std::initializer_list<const char*> allowed)
	{
		if (!value.is_object())
			throw std::invalid_argument("Animation graph value must be an object");
		for (const auto& item : value.items())
		{
			const bool known = std::any_of(allowed.begin(), allowed.end(),
				[&](const char* field) { return item.key() == field; });
			if (!known)
				throw std::invalid_argument("Unknown animation graph field: " + item.key());
		}
	}

	static nlohmann::json SerializeGoal(const VansGraphGoalDefinition& goal)
	{
		return {
			{ "id", goal.goalId }, { "source", GoalSourceToString(goal.source) },
			{ "binding", goal.binding }, { "boneName", goal.boneName },
			{ "poleBoneName", goal.poleBoneName },
			{ "poleOffsetLocal", { goal.poleOffsetLocal.x, goal.poleOffsetLocal.y, goal.poleOffsetLocal.z } },
			{ "positionParameter", goal.positionParameter },
			{ "rotationParameter", goal.rotationParameter }, { "weightParameter", goal.weightParameter },
			{ "weightCurve", goal.weightCurve },
			{ "offsetWeightCurve", goal.offsetWeightCurve },
			{ "fixedPositionModel", { goal.fixedPositionModel.x, goal.fixedPositionModel.y, goal.fixedPositionModel.z } },
			{ "fixedRotationModel", { goal.fixedRotationModel.x, goal.fixedRotationModel.y,
				goal.fixedRotationModel.z, goal.fixedRotationModel.w } },
			{ "fixedPositionWeight", goal.fixedPositionWeight },
			{ "fixedRotationWeight", goal.fixedRotationWeight }
		};
	}

	static void DeserializeGoal(const nlohmann::json& value, VansGraphGoalDefinition& goal)
	{
		RequireOnlyFields(value, { "id", "source", "binding", "boneName", "poleBoneName", "poleOffsetLocal", "positionParameter",
			"rotationParameter", "weightParameter", "weightCurve", "offsetWeightCurve", "fixedPositionModel",
			"fixedRotationModel", "fixedPositionWeight", "fixedRotationWeight" });
		goal.goalId = value.at("id").get<std::string>();
		goal.source = StringToGoalSource(value.at("source").get<std::string>());
		goal.binding = value.at("binding").get<std::string>();
		goal.boneName = value.value("boneName", std::string{});
		goal.poleBoneName = value.value("poleBoneName", std::string{});
		if (value.contains("poleOffsetLocal"))
		{
			const auto& offset = value.at("poleOffsetLocal");
			goal.poleOffsetLocal = { offset.at(0).get<float>(), offset.at(1).get<float>(), offset.at(2).get<float>() };
		}
		goal.positionParameter = value.at("positionParameter").get<std::string>();
		goal.rotationParameter = value.at("rotationParameter").get<std::string>();
		goal.weightParameter = value.at("weightParameter").get<std::string>();
		goal.weightCurve = value.value("weightCurve", std::string{});
		goal.offsetWeightCurve = value.value("offsetWeightCurve", std::string{});
		const auto& position = value.at("fixedPositionModel");
		goal.fixedPositionModel = { position.at(0).get<float>(), position.at(1).get<float>(), position.at(2).get<float>() };
		const auto& rotation = value.at("fixedRotationModel");
		goal.fixedRotationModel = { rotation.at(3).get<float>(), rotation.at(0).get<float>(),
			rotation.at(1).get<float>(), rotation.at(2).get<float>() };
		goal.fixedPositionWeight = value.at("fixedPositionWeight").get<float>();
		goal.fixedRotationWeight = value.at("fixedRotationWeight").get<float>();
	}

	static const char* PlantPivotToString(VansPlantPivot pivot)
	{
		switch (pivot)
		{
		case VansPlantPivot::Heel: return "heel";
		case VansPlantPivot::Ball: return "ball";
		case VansPlantPivot::Ankle: return "ankle";
		}
		throw std::invalid_argument("Invalid Grounding plant pivot enum");
	}

	static VansPlantPivot StringToPlantPivot(const std::string& pivot)
	{
		if (pivot == "heel") return VansPlantPivot::Heel;
		if (pivot == "ball") return VansPlantPivot::Ball;
		if (pivot == "ankle") return VansPlantPivot::Ankle;
		throw std::invalid_argument("Unknown grounding plant pivot: " + pivot);
	}

	static const char* AdditiveModeToString(VansAdditivePoseMode mode)
	{
		switch(mode)
		{
		case VansAdditivePoseMode::LocalSpherical:return "LocalSpherical";
		case VansAdditivePoseMode::LocalLinear:return "LocalLinear";
		case VansAdditivePoseMode::LocalSphericalLeft:return "LocalSphericalLeft";
		case VansAdditivePoseMode::MeshRotationLinear:return "MeshRotationLinear";
		}
		throw std::invalid_argument("Invalid additive mode");
	}
	static VansAdditivePoseMode StringToAdditiveMode(const std::string& mode)
	{
		if(mode=="LocalSpherical")return VansAdditivePoseMode::LocalSpherical;
		if(mode=="LocalLinear")return VansAdditivePoseMode::LocalLinear;
		if(mode=="LocalSphericalLeft")return VansAdditivePoseMode::LocalSphericalLeft;
		if(mode=="MeshRotationLinear")return VansAdditivePoseMode::MeshRotationLinear;
		throw std::invalid_argument("Unknown additive mode: "+mode);
	}

	static nlohmann::json SerializeNodeProperties(const VansAnimGraphNode* node)
	{
		nlohmann::json props = nlohmann::json::object();
		switch (node->GetType())
		{
		case VansAnimGraphNodeType::Clip:
		{
			auto* n = static_cast<const AnimGraphClipNode*>(node);
			props["clipName"] = n->m_ClipName;
			if (!n->m_SyncGroup.empty()) props["syncGroup"] = n->m_SyncGroup;
			props["speed"]    = n->m_Speed;
			if (n->m_StartPosition != 0) props["startPosition"] = n->m_StartPosition;
			if (!n->m_SampleTimeParameter.empty())
				props["sampleTimeParameter"] = n->m_SampleTimeParameter;
			if (n->m_SampleTime >= 0) props["sampleTime"] = n->m_SampleTime;
			if (n->m_SampleTimeOutputs) props["sampleTimeOutputs"] = true;
			if(!n->m_SampleEpochParameter.empty())props["sampleEpochParameter"]=n->m_SampleEpochParameter;
			if(n->m_SampleFromZeroOnEpoch)props["sampleFromZeroOnEpoch"]=true;
			if(n->m_RootMotionReferenceSpace)props["rootMotionReferenceSpace"]=true;
			if (n->m_AdditiveReferenceTime >= 0) props["additiveReferenceTime"] = n->m_AdditiveReferenceTime;
			if (!n->m_AdditiveReferenceClip.empty()) props["additiveReferenceClip"] = n->m_AdditiveReferenceClip;
			if(n->m_AdditiveMode!=VansAdditivePoseMode::LocalSpherical) props["additiveMode"]=AdditiveModeToString(n->m_AdditiveMode);
			props["loop"]     = n->m_Loop;
			if (!n->m_LoopParameter.empty()) props["loopParameter"] = n->m_LoopParameter;
			props["rootMotion"] = n->m_RootMotion;
			break;
		}
		case VansAnimGraphNodeType::Blend:
		{
			auto* n = static_cast<const AnimGraphBlendNode*>(node);
			if (n->m_LinearRotationBlend) props["linearRotationBlend"] = true;
			props["paramName"]  = n->m_ParamName;
			props["fixedAlpha"] = n->m_FixedAlpha;
			if (n->m_MapAlpha) props["alphaMap"] = {n->m_AlphaInMin,n->m_AlphaInMax,n->m_AlphaOutMin,n->m_AlphaOutMax};
			if (n->m_InterpolateAlpha) props["alphaInterp"] = {n->m_AlphaSpeedIncreasing,n->m_AlphaSpeedDecreasing};
			props["useParam"]   = n->m_UseParam;
			break;
		}
		case VansAnimGraphNodeType::Blend1D:
		{
			auto* n = static_cast<const AnimGraphBlend1DNode*>(node);
			props["paramName"]  = n->m_ParamName;
			props["thresholds"] = n->m_Thresholds;
			break;
		}
		case VansAnimGraphNodeType::MultiWayBlend:
		{
			props["weightParameters"] = static_cast<const AnimGraphMultiWayBlendNode*>(node)->m_WeightParameters;
			break;
		}
		case VansAnimGraphNodeType::ModifyCurve:
		{
			const auto* n=static_cast<const AnimGraphModifyCurveNode*>(node);
			if (n->m_Mode!=VansCurveModifyMode::Blend && n->m_Mode!=VansCurveModifyMode::Scale)
				throw std::runtime_error("Invalid ModifyCurve mode");
			props["mode"]=n->m_Mode==VansCurveModifyMode::Scale ? "Scale" : "Blend";
			props["alpha"]=n->m_Alpha;
			props["alphaParameter"]=n->m_AlphaParameter;
			props["curves"]=nlohmann::json::array();
			for (const auto& c:n->m_Curves) props["curves"].push_back({{"name",c.name},{"value",c.value},{"parameter",c.parameter}});
			break;
		}
		case VansAnimGraphNodeType::ComponentBoneScale:
		{
			const auto* n=static_cast<const AnimGraphComponentBoneScaleNode*>(node);
			props["boneName"]=n->m_BoneName;
			props["scale"]={n->m_Scale.x,n->m_Scale.y,n->m_Scale.z};
			props["alpha"]=n->m_Alpha;
			props["alphaParameter"]=n->m_AlphaParameter;
			break;
		}
		case VansAnimGraphNodeType::ComponentBoneTransform:
		{
			const auto* n=static_cast<const AnimGraphComponentBoneTransformNode*>(node);
			props["boneName"]=n->m_BoneName;
			props["positionParameter"]=n->m_PositionParameter;
			props["rotationParameter"]=n->m_RotationParameter;
			props["alphaParameter"]=n->m_AlphaParameter;
			props["alpha"]=n->m_Alpha;
			props["positionAdditive"]=n->m_PositionAdditive;
			props["rotationAdditive"]=n->m_RotationAdditive;
			props["worldSpace"]=n->m_WorldSpace;
			break;
		}
		case VansAnimGraphNodeType::BlendSpace2D:
		{
			auto* n = static_cast<const AnimGraphBlendSpace2DNode*>(node);
			props["xParamName"] = n->m_XParamName;
			props["yParamName"] = n->m_YParamName;
			if (n->m_BilinearGrid) props["bilinearGrid"] = true;
			if(n->m_SampleGrid.IsEnabled())
			{
				const auto& g=n->m_SampleGrid;
				auto& j=props["sampleGrid"];
				j={{"columns",g.columns},{"rows",g.rows},{"minX",g.minX},{"maxX",g.maxX},{"minY",g.minY},{"maxY",g.maxY},{"cells",nlohmann::json::array()}};
				for(const auto& cell:g.cells)
				{
					auto entries=nlohmann::json::array();
					for(const auto& entry:cell)entries.push_back({{"sampleIndex",entry.sampleIndex},{"weight",entry.weight}});
					j["cells"].push_back(std::move(entries));
				}
			}
			if (n->m_CubicFilterWindowX > 0) props["cubicFilterWindowX"] = n->m_CubicFilterWindowX;
			if (n->m_CubicFilterWindowY > 0) props["cubicFilterWindowY"] = n->m_CubicFilterWindowY;
			if (n->m_SynchronizeSamples) props["synchronizeSamples"] = true;
			if (!n->m_SyncGroup.empty()) props["syncGroup"] = n->m_SyncGroup;
			if (n->m_StartPosition != 0) props["startPosition"] = n->m_StartPosition;
			props["samples"] = nlohmann::json::array();
			for (const auto& sample : n->m_Samples)
				props["samples"].push_back({ { "x", sample.x }, { "y", sample.y } });
			break;
		}
		case VansAnimGraphNodeType::IfCondition:
		{
			auto* n = static_cast<const AnimGraphIfConditionNode*>(node);
			props["paramName"] = n->m_ParamName;
			props["op"]        = CompareOpToString(n->m_CompareOp);
			props["floatVal"]  = n->m_FloatVal;
			props["boolVal"]   = n->m_BoolVal;
			props["intVal"]    = n->m_IntVal;
			break;
		}
		case VansAnimGraphNodeType::Switch:
		{
			auto* n = static_cast<const AnimGraphSwitchNode*>(node);
			props["paramName"] = n->m_ParamName;
			props["caseCount"] = n->m_CaseCount;
			break;
		}
		case VansAnimGraphNodeType::BlendListByEnum:
		{
			auto* n = static_cast<const AnimGraphBlendListByEnumNode*>(node);
			props["paramName"] = n->m_ParamName;
			props["enumValues"] = n->m_EnumValues;
			props["blendTimes"] = n->m_BlendTimes;
			props["hermiteCubic"] = n->m_HermiteCubic;
			break;
		}
		case VansAnimGraphNodeType::AdditiveBlend:
		{
			auto* n = static_cast<const AnimGraphAdditiveBlendNode*>(node);
			if(n->m_UseBoneMask)
			{
				nlohmann::json mask;std::string error;
				if(!VansBoneMaskStorage::SerializeToJsonObject(n->m_BoneMask,mask,error))throw std::invalid_argument(error);
				props["boneMask"]=std::move(mask);
			}
			if(n->m_AdditiveMode!=VansAdditivePoseMode::LocalSpherical) props["additiveMode"]=AdditiveModeToString(n->m_AdditiveMode);
			props["paramName"]   = n->m_ParamName;
			props["fixedWeight"] = n->m_FixedWeight;
			props["useParam"]    = n->m_UseParam;
			break;
		}
		case VansAnimGraphNodeType::Inertialization:
			{
				const auto& n=*static_cast<const AnimGraphInertializationNode*>(node);
				props["teleportDistance"]=n.m_TeleportDistance;
				if(!n.m_TriggerParameter.empty()){props["triggerParameter"]=n.m_TriggerParameter;props["durationParameter"]=n.m_DurationParameter;props["duration"]=n.m_Duration;}
			}
			break;
		case VansAnimGraphNodeType::SpeedScale:
		{
			auto* n = static_cast<const AnimGraphSpeedScaleNode*>(node);
			props["paramName"]  = n->m_ParamName;
			props["fixedSpeed"] = n->m_FixedSpeed;
			props["useParam"]   = n->m_UseParam;
			break;
		}
		case VansAnimGraphNodeType::StateMachine:
		{
			auto* n = static_cast<const AnimGraphStateMachineNode*>(node);
			props["defaultState"] = n->m_DefaultStateName;
			if (n->m_SkipFirstUpdateTransition) props["skipFirstUpdateTransition"] = true;
			if (n->m_MaxTransitionsPerFrame != 1) props["maxTransitionsPerFrame"] = n->m_MaxTransitionsPerFrame;
			if (n->m_LinearRotationBlend) props["linearRotationBlend"] = true;

			nlohmann::json statesJson = nlohmann::json::array();
			for (const auto& s : n->m_States)
			{
				statesJson.push_back({
					{ "name", s.name },
					{ "clip", s.clipName },
					{ "poseNodeId", s.poseNodeId },
					{ "speed", s.speed },
					{ "speedParameter", s.speedParameter },
					{ "loop", s.loop },
					{ "rootMotion", s.rootMotion },
					{ "startTime", s.startTime },
					{ "endTime", s.endTime }
				});
				if (s.alwaysResetOnEntry) statesJson.back()["alwaysResetOnEntry"] = true;
				if (s.conduit) statesJson.back()["conduit"] = true;
				if (!s.entryConditionParameter.empty()) statesJson.back()["entryConditionParameter"] = s.entryConditionParameter;
				if (!s.enteredEvent.empty()) statesJson.back()["enteredEvent"] = s.enteredEvent;
				if (!s.leftEvent.empty()) statesJson.back()["leftEvent"] = s.leftEvent;
				if (!s.fullyBlendedEvent.empty()) statesJson.back()["fullyBlendedEvent"] = s.fullyBlendedEvent;
			}
			props["states"] = statesJson;

			nlohmann::json transJson = nlohmann::json::array();
			for (const auto& t : n->m_Transitions)
			{
				nlohmann::json tj;
				tj["from"]          = t.fromState;
				tj["to"]            = t.toState;
				tj["blendDuration"] = t.blendDuration;
				tj["hasExitTime"]   = t.hasExitTime;
				tj["exitTime"]      = t.exitTime;
				if (!t.startEvent.empty()) tj["startEvent"] = t.startEvent;
				if (!t.endEvent.empty()) tj["endEvent"] = t.endEvent;
				if (!t.interruptEvent.empty()) tj["interruptEvent"] = t.interruptEvent;
				if (t.requireSourceFullyBlended) tj["requireSourceFullyBlended"] = true;
				if (t.requireRelevantClipFinished) tj["requireRelevantClipFinished"] = true;
				if (t.inertialization) tj["inertialization"] = true;
				if (t.automaticRemainingTime) tj["automaticRemainingTime"] = true;
				if (t.matchAnyCondition) tj["matchAnyCondition"] = true;
				if (!t.boneBlendFactors.empty()) tj["boneBlendFactors"] = t.boneBlendFactors;
				if (!t.durationScaleCurve.empty())
				{
					tj["durationScaleCurve"] = nlohmann::json::array();
					for (const auto& key : t.durationScaleCurve)
						tj["durationScaleCurve"].push_back({ { "time", key.time }, { "value", key.value },
							{ "arriveTangent", key.arriveTangent }, { "leaveTangent", key.leaveTangent } });
				}
				if (!t.blendCurve.empty())
				{
					tj["blendCurve"] = nlohmann::json::array();
					for (const auto& key : t.blendCurve)
						tj["blendCurve"].push_back({ { "time", key.time }, { "value", key.value },
							{ "arriveTangent", key.arriveTangent }, { "leaveTangent", key.leaveTangent } });
				}

				nlohmann::json condsJson = nlohmann::json::array();
				for (const auto& c : t.conditions)
				{
					condsJson.push_back({
						{ "param", c.paramName },
						{ "op",    CompareOpToString(c.op) },
						{ "floatVal", c.floatVal },
						{ "boolVal",  c.boolVal },
						{ "intVal",   c.intVal }
					});
					if (c.source != AnimatorConditionSource::Parameter)
					{
						condsJson.back()["source"] = c.source == AnimatorConditionSource::MachineWeight ? "machineWeight" : "stateElapsedTime";
						condsJson.back()["machineNodeId"] = c.machineNodeId;
					}
				}
				tj["conditions"] = condsJson;
				transJson.push_back(tj);
			}
			props["transitions"] = transJson;
			break;
		}
		case VansAnimGraphNodeType::MotionMatching:
		{
			auto* n = static_cast<const AnimGraphMotionMatchingNode*>(node);
			props["enableFallbackInput"] = n->m_EnableFallbackInput;
			break;
		}
		case VansAnimGraphNodeType::Slot:
		{
			auto* n = static_cast<const AnimGraphSlotNode*>(node);
			props["slotId"] = n->m_SlotId;
			props["enableFallbackInput"] = n->m_EnableFallbackInput;
			if (n->m_LinearRotationBlend) props["linearRotationBlend"] = true;
			break;
		}
		case VansAnimGraphNodeType::SaveCachedPose:
			props["cacheName"] = static_cast<const AnimGraphSaveCachedPoseNode*>(node)->m_CacheName;
			break;
		case VansAnimGraphNodeType::UseCachedPose:
			props["cacheName"] = static_cast<const AnimGraphUseCachedPoseNode*>(node)->m_CacheName;
			break;
		case VansAnimGraphNodeType::PoseSnapshot:
			props["snapshotName"] = static_cast<const AnimGraphPoseSnapshotNode*>(node)->m_SnapshotName;
			break;
		case VansAnimGraphNodeType::PoseHistoryBlend:
		{
			const auto& n=*static_cast<const AnimGraphPoseHistoryBlendNode*>(node);
			props={{"revisionParameter",n.m_RevisionParameter},{"alphaParameter",n.m_AlphaParameter},{"modeParameter",n.m_ModeParameter},
				{"maskIndexParameter",n.m_MaskIndexParameter},{"activeParameter",n.m_ActiveParameter},{"unionMaskCoverage",n.m_UnionMaskCoverage},
				{"outputWeightParameter",n.m_OutputWeightParameter},{"retainCurrentMaskWeights",n.m_RetainCurrentMaskWeights},
				{"historySnapshotName",n.m_HistorySnapshotName},{"historySnapshotParameter",n.m_HistorySnapshotParameter},
				{"alignRootChildren",n.m_AlignRootChildren},{"dampingSeconds",n.m_DampingSeconds},{"masks",nlohmann::json::array()}};
			std::string error;for(const auto& mask:n.m_Masks){nlohmann::json encoded;if(!VansBoneMaskStorage::SerializeToJsonObject(mask,encoded,error))throw std::invalid_argument(error);props["masks"].push_back(encoded);}
			if(n.m_DampingSeconds>0){nlohmann::json encoded;if(!VansBoneMaskStorage::SerializeToJsonObject(n.m_DampingMask,encoded,error))throw std::invalid_argument(error);props["dampingMask"]=encoded;}
			break;
		}
		case VansAnimGraphNodeType::LayeredBlendPerBone:
		{
			const auto* n = static_cast<const AnimGraphLayeredBlendPerBoneNode*>(node);
			props["blendMode"] = n->m_BlendMode == VansLayerBlendMode::Additive ? "additive" : "override";
			props["curveBlendMode"] = VansLayerCurveModeName(n->m_CurveBlendMode);
			props["rotationSpace"] = n->m_RotationSpace == VansRotationBlendSpace::Mesh ? "mesh" : "local";
			props["linearRotationBlend"] = n->m_LinearRotationBlend;
			props["weightParameter"] = n->m_WeightParameter;
			props["fixedWeight"] = n->m_FixedWeight;
			props["useWeightParameter"] = n->m_UseWeightParameter;
			props["applyAdditiveInput"] = n->m_ApplyAdditiveInput;
			if (n->m_MeshSpaceRotationOnly) props["meshSpaceRotationOnly"] = true;
			props["mask"] = {
				{ "id", n->m_Mask.id }, { "name", n->m_Mask.name },
				{ "defaultWeight", n->m_Mask.defaultWeight },
				{ "branchRules", nlohmann::json::array() },
				{ "explicitWeights", n->m_Mask.explicitWeights }
			};
			if(!n->m_Mask.explicitChannelWeights.empty())
				for(const auto& [bone,weights]:n->m_Mask.explicitChannelWeights)
					props["mask"]["explicitChannelWeights"][bone]={weights.x,weights.y,weights.z};
			for (const auto& rule : n->m_Mask.branchRules)
				props["mask"]["branchRules"].push_back({
					{ "id", rule.id },
					{ "mode", rule.mode == VansBoneMaskRuleMode::Exclude ? "exclude" : "include" },
					{ "rootBone", rule.rootBone }, { "includeDescendants", rule.includeDescendants },
					{ "maxDepth", rule.maxDepth }, { "rootWeight", rule.rootWeight },
					{ "endWeight", rule.endWeight },
					{ "falloff", rule.falloff == VansBoneMaskFalloff::SmoothStep ? "smoothStep" :
						rule.falloff == VansBoneMaskFalloff::Constant ? "constant" : "linear" }
				});
			break;
		}
		case VansAnimGraphNodeType::PoseCheckpoint:
		{
			const auto* n = static_cast<const AnimGraphPoseCheckpointNode*>(node);
			props = { { "checkpoint", n->m_CheckpointId }, { "bones", n->m_Bones } };
			break;
		}
		case VansAnimGraphNodeType::TargetPoseInput:
			break;
		case VansAnimGraphNodeType::Goal:
			props["goal"] = SerializeGoal(static_cast<const AnimGraphGoalNode*>(node)->m_Goal); break;
		case VansAnimGraphNodeType::AimConstraint:
		{
			const auto* n = static_cast<const AnimGraphAimConstraintNode*>(node);
			props = { { "chain", n->m_ChainId }, { "target", SerializeGoal(n->m_Target) },
				{ "mode", n->m_Settings.mode == VansAimConstraintMode::LookAtPoint ? "lookAtPoint" :
					n->m_Settings.mode == VansAimConstraintMode::LookAtDirection ? "lookAtDirection" :
					n->m_Settings.mode == VansAimConstraintMode::WeaponRay ? "weaponRay" : "pitchOffset" },
				{ "directionParameter", n->m_DirectionParameter },
				{ "directionWeightParameter", n->m_DirectionWeightParameter },
				{ "directionIsWorldSpace", n->m_DirectionIsWorldSpace },
				{ "pivotBone", n->m_PivotBone },
				{ "yawLimitDegrees", { n->m_Settings.yawLimitDegrees.x, n->m_Settings.yawLimitDegrees.y } },
				{ "pitchLimitDegrees", { n->m_Settings.pitchLimitDegrees.x, n->m_Settings.pitchLimitDegrees.y } },
				{ "targetHalfLife", n->m_TargetHalfLife },
				{ "maxAngularSpeedDegrees", n->m_Settings.maxAngularSpeedDegrees },
				{ "weight", n->m_Settings.weight } };
			if(n->m_TargetIsWorldSpace) props["targetIsWorldSpace"] = true;
			if (n->m_Settings.mode == VansAimConstraintMode::WeaponRay)
			{
				props["geometryBone"] = n->m_GeometryBone;
				props["muzzleLocal"] = {n->m_Settings.muzzleLocal.x,n->m_Settings.muzzleLocal.y,n->m_Settings.muzzleLocal.z};
				props["barrelLocal"] = {n->m_Settings.barrelLocal.x,n->m_Settings.barrelLocal.y,n->m_Settings.barrelLocal.z};
			}
			break;
		}
		case VansAnimGraphNodeType::Grounding:
		{
			const auto& s = static_cast<const AnimGraphGroundingNode*>(node)->m_Settings;
			props = { { "contacts", s.contacts }, { "plantSignal", s.plantSignal }, { "weight", s.weight },
				{ "query", { { "profile", s.query.profile },
					{ "startDistanceAgainstApproach", s.query.startDistanceAgainstApproach },
					{ "endDistanceAlongApproach", s.query.endDistanceAlongApproach },
					{ "maxStepUp", s.query.maxStepUp }, { "maxStepDown", s.query.maxStepDown },
					{ "maxSlopeDegrees", s.query.maxSlopeDegrees },
					{ "maxPlaneResidual", s.query.maxPlaneResidual },
					{ "maxNormalDeviationDegrees", s.query.maxNormalDeviationDegrees } } },
				{ "plant", { { "lockEnabled", s.plant.lockEnabled },
					{ "enterPhase", s.plant.enterPhase }, { "exitPhase", s.plant.exitPhase },
					{ "unplantDistance", s.plant.unplantDistance }, { "replantDistance", s.plant.replantDistance },
					{ "unplantAngleDegrees", s.plant.unplantAngleDegrees },
					{ "replantAngleDegrees", s.plant.replantAngleDegrees },
					{ "pivot", PlantPivotToString(s.plant.pivot) },
					{ "weightHalfLife", s.plant.weightHalfLife } } },
				{ "alignment", { { "fullContactHeight", s.alignment.fullContactHeight },
					{ "contactFadeHeight", s.alignment.contactFadeHeight },
					{ "normalHalfLife", s.alignment.normalHalfLife },
					{ "rotationWeight", s.alignment.rotationWeight } } },
				{ "pelvis", { { "maxUpOffset", s.pelvis.maxUpOffset },
					{ "maxDownOffset", s.pelvis.maxDownOffset },
					{ "maxHorizontalOffset", s.pelvis.maxHorizontalOffset },
					{ "halfLife", s.pelvis.halfLife } } } };
			break;
		}
		case VansAnimGraphNodeType::LimbIK:
		{
			const auto* n = static_cast<const AnimGraphLimbIKNode*>(node);
			const char* rotationMode = nullptr;
			switch (n->m_Settings.tipRotationMode)
			{
			case VansLimbTipRotationMode::PreserveInput: rotationMode = "preserveInput"; break;
			case VansLimbTipRotationMode::MatchGoal: rotationMode = "matchGoal"; break;
			case VansLimbTipRotationMode::FollowChain: rotationMode = "followChain"; break;
			default: throw std::invalid_argument("Invalid Limb IK tip rotation enum");
			}
			props = { { "chains", n->m_ChainIds }, { "tipRotationMode", rotationMode },
				{ "positionTolerance", n->m_Settings.positionTolerance }, { "weight", n->m_Settings.weight },
				{ "commitClampedPose", n->m_Settings.commitClampedPose },
				{ "linearPoseBlend", n->m_Settings.linearPoseBlend } };
			break;
		}
		case VansAnimGraphNodeType::SplineIK:
		{
			const auto& n = *static_cast<const AnimGraphSplineIKNode*>(node);
			nlohmann::json points = nlohmann::json::array();
			for (const auto& point : n.m_ControlPoints) points.push_back(SerializeGoal(point));
			props = {{"profile", n.m_SplineChainId}, {"controlPoints", std::move(points)},
				{"weight", n.m_Settings.weight}, {"rollDegrees", n.m_Settings.rollDegrees},
				{"startTwistDegrees", n.m_Settings.startTwistDegrees}, {"endTwistDegrees", n.m_Settings.endTwistDegrees},
				{"positionTolerance", n.m_Settings.positionTolerance}, {"weightParameter", n.m_WeightParameter},
				{"rollParameter", n.m_RollParameter}, {"startTwistParameter", n.m_StartTwistParameter},
				{"endTwistParameter", n.m_EndTwistParameter}};
			break;
		}
		case VansAnimGraphNodeType::RotationDistribution:
			props = {{"profile", static_cast<const AnimGraphRotationDistributionNode*>(node)->m_RotationProfileId}};
			break;
		case VansAnimGraphNodeType::ChainIK:
		{
			const auto* n = static_cast<const AnimGraphChainIKNode*>(node);
			props = { { "chains", n->m_ChainIds }, { "maxIterations", n->m_Settings.maxIterations },
				{ "positionTolerance", n->m_Settings.positionTolerance }, { "weight", n->m_Settings.weight },
				{ "commitClampedPose", n->m_Settings.commitClampedPose } };
			break;
		}
		default:
			break;
		}
		return props;
	}

	// 反序列化节点属性
	static void DeserializeNodeProperties(VansAnimGraphNode* node, const nlohmann::json& props)
	{
		switch (node->GetType())
		{
		case VansAnimGraphNodeType::Entry:
		case VansAnimGraphNodeType::Output:
			RequireOnlyFields(props, {});
			break;
		case VansAnimGraphNodeType::Clip:
		{
			RequireOnlyFields(props, { "clipName", "speed", "loop", "loopParameter", "rootMotion", "rootMotionReferenceSpace", "sampleTimeParameter", "sampleTime", "sampleTimeOutputs", "sampleEpochParameter", "sampleFromZeroOnEpoch", "startPosition", "additiveReferenceTime", "additiveReferenceClip", "additiveMode", "syncGroup" });
			auto* n = static_cast<AnimGraphClipNode*>(node);
			if (props.contains("clipName")) n->m_ClipName = props["clipName"].get<std::string>();
			n->m_SyncGroup = props.value("syncGroup", std::string{});
			if (props.contains("speed"))    n->m_Speed    = props["speed"].get<float>();
			n->m_StartPosition = props.value("startPosition", 0.0f);
			if (props.contains("sampleTimeParameter")) n->m_SampleTimeParameter = props["sampleTimeParameter"].get<std::string>();
			if (props.contains("sampleTime")) n->m_SampleTime = props["sampleTime"].get<float>();
			n->m_SampleTimeOutputs = props.value("sampleTimeOutputs", false);
			n->m_SampleEpochParameter=props.value("sampleEpochParameter",std::string{});
			n->m_SampleFromZeroOnEpoch=props.value("sampleFromZeroOnEpoch",false);
			n->m_RootMotionReferenceSpace=props.value("rootMotionReferenceSpace",false);
			n->m_AdditiveReferenceTime = props.value("additiveReferenceTime", -1.0f);
			n->m_AdditiveReferenceClip = props.value("additiveReferenceClip", std::string{});
			n->m_AdditiveMode=StringToAdditiveMode(props.value("additiveMode",std::string("LocalSpherical")));
			if (props.contains("loop"))     n->m_Loop     = props["loop"].get<bool>();
			if (props.contains("loopParameter")) n->m_LoopParameter = props["loopParameter"].get<std::string>();
			if (props.contains("rootMotion")) n->m_RootMotion = props["rootMotion"].get<bool>();
			break;
		}
		case VansAnimGraphNodeType::Blend:
		{
			RequireOnlyFields(props, { "paramName", "fixedAlpha", "useParam", "alphaMap", "alphaInterp", "linearRotationBlend" });
			auto* n = static_cast<AnimGraphBlendNode*>(node);
			n->m_LinearRotationBlend = props.value("linearRotationBlend", false);
			if (props.contains("alphaMap"))
			{
				const auto& map = props.at("alphaMap");
				if (!map.is_array() || map.size()!=4) throw std::runtime_error("alphaMap requires four range values");
				n->m_MapAlpha = true;
				n->m_AlphaInMin=map.at(0).get<float>(); n->m_AlphaInMax=map.at(1).get<float>();
				n->m_AlphaOutMin=map.at(2).get<float>(); n->m_AlphaOutMax=map.at(3).get<float>();
			}
			if (props.contains("alphaInterp"))
			{
				const auto& speed = props.at("alphaInterp");
				if (!speed.is_array() || speed.size()!=2) throw std::runtime_error("alphaInterp requires increasing/decreasing speeds");
				n->m_InterpolateAlpha = true;
				n->m_AlphaSpeedIncreasing=speed.at(0).get<float>(); n->m_AlphaSpeedDecreasing=speed.at(1).get<float>();
			}
			if (props.contains("paramName"))  n->m_ParamName  = props["paramName"].get<std::string>();
			if (props.contains("fixedAlpha")) n->m_FixedAlpha = props["fixedAlpha"].get<float>();
			if (props.contains("useParam"))   n->m_UseParam   = props["useParam"].get<bool>();
			break;
		}
		case VansAnimGraphNodeType::Blend1D:
		{
			RequireOnlyFields(props, { "paramName", "thresholds" });
			auto* n = static_cast<AnimGraphBlend1DNode*>(node);
			if (props.contains("paramName"))  n->m_ParamName  = props["paramName"].get<std::string>();
			if (props.contains("thresholds")) n->m_Thresholds = props["thresholds"].get<std::vector<float>>();
			break;
		}
		case VansAnimGraphNodeType::MultiWayBlend:
		{
			RequireOnlyFields(props, { "weightParameters" });
			static_cast<AnimGraphMultiWayBlendNode*>(node)->m_WeightParameters =
				props.at("weightParameters").get<std::vector<std::string>>();
			break;
		}
		case VansAnimGraphNodeType::ModifyCurve:
		{
			RequireOnlyFields(props,{"mode","alpha","alphaParameter","curves"});
			auto* n=static_cast<AnimGraphModifyCurveNode*>(node);
			const auto mode=props.at("mode").get<std::string>();
			if (mode!="Blend" && mode!="Scale") throw std::runtime_error("Invalid ModifyCurve mode");
			n->m_Mode=mode=="Scale" ? VansCurveModifyMode::Scale : VansCurveModifyMode::Blend;
			n->m_Alpha=props.at("alpha").get<float>();
			n->m_AlphaParameter=props.at("alphaParameter").get<std::string>();
			n->m_Curves.clear();
			for (const auto& c:props.at("curves"))
			{
				RequireOnlyFields(c,{"name","value","parameter"});
				n->m_Curves.push_back({c.at("name").get<std::string>(),c.at("value").get<float>(),c.at("parameter").get<std::string>()});
			}
			break;
		}
		case VansAnimGraphNodeType::ComponentBoneScale:
		{
			RequireOnlyFields(props,{"boneName","scale","alpha","alphaParameter"});
			auto* n=static_cast<AnimGraphComponentBoneScaleNode*>(node);
			n->m_BoneName=props.at("boneName").get<std::string>();
			const auto scale=props.at("scale").get<std::vector<float>>();
			if(scale.size()!=3)throw std::runtime_error("ComponentBoneScale requires three scale components");
			n->m_Scale={scale[0],scale[1],scale[2]};
			n->m_Alpha=props.at("alpha").get<float>();
			n->m_AlphaParameter=props.at("alphaParameter").get<std::string>();
			break;
		}
		case VansAnimGraphNodeType::ComponentBoneTransform:
		{
			RequireOnlyFields(props,{"boneName","positionParameter","rotationParameter",
				"alphaParameter","alpha","positionAdditive","rotationAdditive","worldSpace"});
			auto* n=static_cast<AnimGraphComponentBoneTransformNode*>(node);
			n->m_BoneName=props.at("boneName").get<std::string>();
			n->m_PositionParameter=props.at("positionParameter").get<std::string>();
			n->m_RotationParameter=props.at("rotationParameter").get<std::string>();
			n->m_AlphaParameter=props.at("alphaParameter").get<std::string>();
			n->m_Alpha=props.at("alpha").get<float>();
			n->m_PositionAdditive=props.at("positionAdditive").get<bool>();
			n->m_RotationAdditive=props.at("rotationAdditive").get<bool>();
			n->m_WorldSpace=props.at("worldSpace").get<bool>();
			break;
		}
		case VansAnimGraphNodeType::BlendSpace2D:
		{
			auto* n = static_cast<AnimGraphBlendSpace2DNode*>(node);
			RequireOnlyFields(props, { "xParamName", "yParamName", "samples", "bilinearGrid", "sampleGrid", "cubicFilterWindowX", "cubicFilterWindowY", "synchronizeSamples", "startPosition", "syncGroup" });
			n->m_XParamName = props.at("xParamName").get<std::string>();
			n->m_YParamName = props.at("yParamName").get<std::string>();
			n->m_BilinearGrid = props.value("bilinearGrid", false);
			n->m_SampleGrid={};
			if(props.contains("sampleGrid"))
			{
				const auto& j=props.at("sampleGrid");
				RequireOnlyFields(j,{"columns","rows","minX","maxX","minY","maxY","cells"});
				auto& g=n->m_SampleGrid;
				g.columns=j.at("columns").get<int>();g.rows=j.at("rows").get<int>();
				g.minX=j.at("minX").get<float>();g.maxX=j.at("maxX").get<float>();
				g.minY=j.at("minY").get<float>();g.maxY=j.at("maxY").get<float>();
				if(!j.at("cells").is_array())throw std::runtime_error("sampleGrid cells must be an array");
				for(const auto& cell:j.at("cells"))
				{
					if(!cell.is_array())throw std::runtime_error("sampleGrid cell must be an array");
					g.cells.emplace_back();
					for(const auto& entry:cell)
					{
						RequireOnlyFields(entry,{"sampleIndex","weight"});
						g.cells.back().push_back({entry.at("sampleIndex").get<int>(),entry.at("weight").get<float>()});
					}
				}
			}
			n->m_CubicFilterWindowX = props.value("cubicFilterWindowX", 0.0f);
			n->m_CubicFilterWindowY = props.value("cubicFilterWindowY", 0.0f);
			n->m_SynchronizeSamples = props.value("synchronizeSamples", false);
			n->m_SyncGroup = props.value("syncGroup", std::string{});
			n->m_StartPosition = props.value("startPosition", 0.0f);
			n->m_Samples.clear();
			for (const auto& sample : props.at("samples"))
			{
				RequireOnlyFields(sample, { "x", "y" });
				n->m_Samples.push_back({ sample.at("x").get<float>(), sample.at("y").get<float>() });
			}
			break;
		}
		case VansAnimGraphNodeType::IfCondition:
		{
			RequireOnlyFields(props, { "paramName", "op", "floatVal", "boolVal", "intVal" });
			auto* n = static_cast<AnimGraphIfConditionNode*>(node);
			if (props.contains("paramName")) n->m_ParamName = props["paramName"].get<std::string>();
			if (props.contains("op"))        n->m_CompareOp = StringToCompareOp(props["op"].get<std::string>());
			if (props.contains("floatVal"))  n->m_FloatVal  = props["floatVal"].get<float>();
			if (props.contains("boolVal"))   n->m_BoolVal   = props["boolVal"].get<bool>();
			if (props.contains("intVal"))    n->m_IntVal    = props["intVal"].get<int>();
			break;
		}
		case VansAnimGraphNodeType::Switch:
		{
			RequireOnlyFields(props, { "paramName", "caseCount" });
			auto* n = static_cast<AnimGraphSwitchNode*>(node);
			if (props.contains("paramName")) n->m_ParamName = props["paramName"].get<std::string>();
			if (props.contains("caseCount")) n->m_CaseCount = props["caseCount"].get<int>();
			break;
		}
		case VansAnimGraphNodeType::BlendListByEnum:
		{
			RequireOnlyFields(props, { "paramName", "enumValues", "blendTimes", "hermiteCubic" });
			auto* n = static_cast<AnimGraphBlendListByEnumNode*>(node);
			if (props.contains("paramName")) n->m_ParamName = props["paramName"].get<std::string>();
			if (props.contains("enumValues")) n->m_EnumValues = props["enumValues"].get<std::vector<int>>();
			if (props.contains("blendTimes")) n->m_BlendTimes = props["blendTimes"].get<std::vector<float>>();
			if (props.contains("hermiteCubic")) n->m_HermiteCubic = props["hermiteCubic"].get<bool>();
			break;
		}
		case VansAnimGraphNodeType::AdditiveBlend:
		{
			RequireOnlyFields(props, { "paramName", "fixedWeight", "useParam", "additiveMode", "boneMask" });
			auto* n = static_cast<AnimGraphAdditiveBlendNode*>(node);
			n->m_UseBoneMask=props.contains("boneMask");
			if(n->m_UseBoneMask)
			{
				std::string error;if(!VansBoneMaskStorage::DeserializeFromJsonObject(props.at("boneMask"),n->m_BoneMask,error))throw std::invalid_argument(error);
			}
			n->m_AdditiveMode=StringToAdditiveMode(props.value("additiveMode",std::string("LocalSpherical")));
			if (props.contains("paramName"))   n->m_ParamName   = props["paramName"].get<std::string>();
			if (props.contains("fixedWeight")) n->m_FixedWeight = props["fixedWeight"].get<float>();
			if (props.contains("useParam"))    n->m_UseParam    = props["useParam"].get<bool>();
			break;
		}
		case VansAnimGraphNodeType::Inertialization:
			RequireOnlyFields(props, {"teleportDistance","triggerParameter","durationParameter","duration"});
			static_cast<AnimGraphInertializationNode*>(node)->m_TeleportDistance = props.value("teleportDistance", 3.0f);
			static_cast<AnimGraphInertializationNode*>(node)->m_TriggerParameter=props.value("triggerParameter",std::string{});
			static_cast<AnimGraphInertializationNode*>(node)->m_DurationParameter=props.value("durationParameter",std::string{});
			static_cast<AnimGraphInertializationNode*>(node)->m_Duration=props.value("duration",.2f);
			break;
		case VansAnimGraphNodeType::SpeedScale:
		{
			RequireOnlyFields(props, { "paramName", "fixedSpeed", "useParam" });
			auto* n = static_cast<AnimGraphSpeedScaleNode*>(node);
			if (props.contains("paramName"))  n->m_ParamName  = props["paramName"].get<std::string>();
			if (props.contains("fixedSpeed")) n->m_FixedSpeed = props["fixedSpeed"].get<float>();
			if (props.contains("useParam"))   n->m_UseParam   = props["useParam"].get<bool>();
			break;
		}
		case VansAnimGraphNodeType::StateMachine:
		{
			RequireOnlyFields(props, { "defaultState", "states", "transitions", "skipFirstUpdateTransition", "maxTransitionsPerFrame", "linearRotationBlend" });
			auto* n = static_cast<AnimGraphStateMachineNode*>(node);
			n->m_SkipFirstUpdateTransition = props.value("skipFirstUpdateTransition", false);
			n->m_MaxTransitionsPerFrame = props.value("maxTransitionsPerFrame", 1);
			n->m_LinearRotationBlend = props.value("linearRotationBlend", false);
			if (props.contains("defaultState"))
				n->m_DefaultStateName = props["defaultState"].get<std::string>();

			if (props.contains("states"))
			{
				for (const auto& sj : props["states"])
				{
					RequireOnlyFields(sj, { "name", "clip", "poseNodeId", "speed",
						"speedParameter", "loop", "rootMotion", "startTime", "endTime", "alwaysResetOnEntry", "conduit", "entryConditionParameter", "enteredEvent", "leftEvent", "fullyBlendedEvent" });
					AnimatorState s;
					s.enteredEvent = sj.value("enteredEvent", std::string{});
					s.leftEvent = sj.value("leftEvent", std::string{});
					s.fullyBlendedEvent = sj.value("fullyBlendedEvent", std::string{});
					s.alwaysResetOnEntry = sj.value("alwaysResetOnEntry", false);
					s.conduit = sj.value("conduit", false);
					s.entryConditionParameter = sj.value("entryConditionParameter", std::string{});
					if (sj.contains("name"))       s.name       = sj["name"].get<std::string>();
					if (sj.contains("clip"))        s.clipName   = sj["clip"].get<std::string>();
					if (sj.contains("poseNodeId")) s.poseNodeId  = sj["poseNodeId"].get<int>();
					if (sj.contains("speed"))       s.speed      = sj["speed"].get<float>();
					if (sj.contains("speedParameter")) s.speedParameter = sj["speedParameter"].get<std::string>();
					if (sj.contains("loop"))        s.loop       = sj["loop"].get<bool>();
					if (sj.contains("rootMotion"))  s.rootMotion = sj["rootMotion"].get<bool>();
					if (sj.contains("startTime"))   s.startTime  = sj["startTime"].get<float>();
					if (sj.contains("endTime"))     s.endTime    = sj["endTime"].get<float>();
					n->m_States.push_back(s);
				}
			}

			if (props.contains("transitions"))
			{
				for (const auto& tj : props["transitions"])
				{
					RequireOnlyFields(tj, { "from", "to", "blendDuration", "hasExitTime",
						"exitTime", "conditions", "blendCurve", "durationScaleCurve", "requireSourceFullyBlended", "requireRelevantClipFinished", "inertialization", "automaticRemainingTime", "matchAnyCondition", "boneBlendFactors", "startEvent", "endEvent", "interruptEvent" });
					AnimatorTransition t;
					t.startEvent = tj.value("startEvent", std::string{});
					t.endEvent = tj.value("endEvent", std::string{});
					t.interruptEvent = tj.value("interruptEvent", std::string{});
					if (tj.contains("from"))          t.fromState     = tj["from"].get<std::string>();
					if (tj.contains("to"))            t.toState       = tj["to"].get<std::string>();
					if (tj.contains("blendDuration")) t.blendDuration = tj["blendDuration"].get<float>();
					if (tj.contains("hasExitTime"))   t.hasExitTime   = tj["hasExitTime"].get<bool>();
					if (tj.contains("exitTime"))      t.exitTime      = tj["exitTime"].get<float>();
					t.requireSourceFullyBlended = tj.value("requireSourceFullyBlended", false);
					t.requireRelevantClipFinished = tj.value("requireRelevantClipFinished", false);
					t.inertialization = tj.value("inertialization", false);
					t.automaticRemainingTime = tj.value("automaticRemainingTime", false);
					t.matchAnyCondition = tj.value("matchAnyCondition", false);
					if (tj.contains("boneBlendFactors")) t.boneBlendFactors = tj["boneBlendFactors"].get<std::unordered_map<std::string, float>>();
					if (tj.contains("durationScaleCurve")) for (const auto& key : tj["durationScaleCurve"])
					{
						RequireOnlyFields(key, { "time", "value", "arriveTangent", "leaveTangent" });
						t.durationScaleCurve.push_back({ key.at("time").get<float>(), key.at("value").get<float>(),
							key.at("arriveTangent").get<float>(), key.at("leaveTangent").get<float>() });
					}
					if (tj.contains("blendCurve")) for (const auto& key : tj["blendCurve"])
					{
						RequireOnlyFields(key, { "time", "value", "arriveTangent", "leaveTangent" });
						t.blendCurve.push_back({ key.at("time").get<float>(), key.at("value").get<float>(),
							key.at("arriveTangent").get<float>(), key.at("leaveTangent").get<float>() });
					}

					if (tj.contains("conditions"))
					{
						for (const auto& cj : tj["conditions"])
						{
							RequireOnlyFields(cj, { "param", "op", "floatVal", "boolVal", "intVal", "source", "machineNodeId" });
							TransitionCondition cond;
							const auto source = cj.value("source", std::string("parameter"));
							if (source == "machineWeight") cond.source = AnimatorConditionSource::MachineWeight;
							else if (source == "stateElapsedTime") cond.source = AnimatorConditionSource::StateElapsedTime;
							else if (source != "parameter") throw std::invalid_argument("Unknown transition condition source: " + source);
							cond.machineNodeId = cj.value("machineNodeId", -1);
							if (cj.contains("param"))    cond.paramName = cj["param"].get<std::string>();
							if (cj.contains("op"))       cond.op = StringToCompareOp(cj["op"].get<std::string>());
							if (cj.contains("floatVal")) cond.floatVal = cj["floatVal"].get<float>();
							if (cj.contains("boolVal"))  cond.boolVal  = cj["boolVal"].get<bool>();
							if (cj.contains("intVal"))   cond.intVal   = cj["intVal"].get<int>();
							t.conditions.push_back(cond);
						}
					}
					n->m_Transitions.push_back(t);
				}
			}
			break;
		}
		case VansAnimGraphNodeType::MotionMatching:
		{
			RequireOnlyFields(props, { "enableFallbackInput" });
			auto* n = static_cast<AnimGraphMotionMatchingNode*>(node);
			if (props.contains("enableFallbackInput"))
				n->m_EnableFallbackInput = props["enableFallbackInput"].get<bool>();
			break;
		}
		case VansAnimGraphNodeType::Slot:
		{
			RequireOnlyFields(props, { "slotId", "enableFallbackInput", "linearRotationBlend" });
			auto* n = static_cast<AnimGraphSlotNode*>(node);
			n->m_LinearRotationBlend = props.value("linearRotationBlend", false);
			if (props.contains("slotId")) n->m_SlotId = props["slotId"].get<std::string>();
			if (props.contains("enableFallbackInput"))
				n->m_EnableFallbackInput = props["enableFallbackInput"].get<bool>();
			break;
		}
		case VansAnimGraphNodeType::SaveCachedPose:
		{
			RequireOnlyFields(props, { "cacheName" });
			auto* n = static_cast<AnimGraphSaveCachedPoseNode*>(node);
			if (props.contains("cacheName")) n->m_CacheName = props["cacheName"].get<std::string>();
			break;
		}
		case VansAnimGraphNodeType::UseCachedPose:
		{
			RequireOnlyFields(props, { "cacheName" });
			auto* n = static_cast<AnimGraphUseCachedPoseNode*>(node);
			if (props.contains("cacheName")) n->m_CacheName = props["cacheName"].get<std::string>();
			break;
		}
		case VansAnimGraphNodeType::PoseSnapshot:
		{
			RequireOnlyFields(props, { "snapshotName" });
			auto* n = static_cast<AnimGraphPoseSnapshotNode*>(node);
			if (props.contains("snapshotName")) n->m_SnapshotName = props["snapshotName"].get<std::string>();
			break;
		}
		case VansAnimGraphNodeType::PoseHistoryBlend:
		{
			RequireOnlyFields(props,{"revisionParameter","alphaParameter","modeParameter","maskIndexParameter","activeParameter","unionMaskCoverage","alignRootChildren","dampingSeconds","masks","dampingMask","outputWeightParameter","retainCurrentMaskWeights","historySnapshotName","historySnapshotParameter"});
			auto& n=*static_cast<AnimGraphPoseHistoryBlendNode*>(node);
			n.m_RevisionParameter=props.at("revisionParameter").get<std::string>();n.m_AlphaParameter=props.at("alphaParameter").get<std::string>();
			n.m_ModeParameter=props.value("modeParameter","");n.m_MaskIndexParameter=props.value("maskIndexParameter","");n.m_ActiveParameter=props.value("activeParameter","");
			n.m_OutputWeightParameter=props.value("outputWeightParameter","");n.m_RetainCurrentMaskWeights=props.value("retainCurrentMaskWeights",false);
			n.m_HistorySnapshotName=props.value("historySnapshotName","");n.m_HistorySnapshotParameter=props.value("historySnapshotParameter","");
			n.m_UnionMaskCoverage=props.value("unionMaskCoverage",false);n.m_AlignRootChildren=props.value("alignRootChildren",false);n.m_DampingSeconds=props.value("dampingSeconds",0.f);
			std::string error;
			if(props.contains("masks")){if(!props["masks"].is_array())throw std::invalid_argument("Pose history masks must be an array");for(const auto& value:props["masks"]){VansBoneMaskAsset mask;if(!VansBoneMaskStorage::DeserializeFromJsonObject(value,mask,error))throw std::invalid_argument(error);n.m_Masks.push_back(std::move(mask));}}
			if(props.contains("dampingMask") && !VansBoneMaskStorage::DeserializeFromJsonObject(props["dampingMask"],n.m_DampingMask,error))throw std::invalid_argument(error);
			break;
		}
		case VansAnimGraphNodeType::LayeredBlendPerBone:
		{
			RequireOnlyFields(props, { "blendMode", "curveBlendMode", "rotationSpace", "linearRotationBlend", "weightParameter",
				"fixedWeight", "useWeightParameter", "applyAdditiveInput", "meshSpaceRotationOnly", "mask" });
			auto* n = static_cast<AnimGraphLayeredBlendPerBoneNode*>(node);
			if (props.contains("curveBlendMode") && !VansParseLayerCurveMode(
				props["curveBlendMode"].get<std::string>(), n->m_CurveBlendMode))
				throw std::invalid_argument("Unknown layered curve blend mode");
			if (props.contains("blendMode"))
			{
				const std::string value = props["blendMode"].get<std::string>();
				if (value == "additive") n->m_BlendMode = VansLayerBlendMode::Additive;
				else if (value == "override") n->m_BlendMode = VansLayerBlendMode::Override;
				else throw std::invalid_argument("Unknown layered blend mode: " + value);
			}
			if (props.contains("rotationSpace"))
			{
				const std::string value = props["rotationSpace"].get<std::string>();
				if (value == "local") n->m_RotationSpace = VansRotationBlendSpace::Local;
				else if (value == "mesh") n->m_RotationSpace = VansRotationBlendSpace::Mesh;
				else throw std::invalid_argument("Unknown layered blend rotation space: " + value);
			}
			if (props.contains("weightParameter")) n->m_WeightParameter = props["weightParameter"].get<std::string>();
			if (props.contains("fixedWeight")) n->m_FixedWeight = props["fixedWeight"].get<float>();
			if (props.contains("useWeightParameter")) n->m_UseWeightParameter = props["useWeightParameter"].get<bool>();
			if (props.contains("applyAdditiveInput")) n->m_ApplyAdditiveInput = props["applyAdditiveInput"].get<bool>();
			n->m_MeshSpaceRotationOnly = props.value("meshSpaceRotationOnly", false);
			n->m_LinearRotationBlend = props.value("linearRotationBlend", false);
			if (props.contains("mask"))
			{
				const auto& mask = props["mask"];
				RequireOnlyFields(mask, { "id", "name", "defaultWeight", "branchRules", "explicitWeights", "explicitChannelWeights" });
				n->m_Mask.id = mask.value("id", "inline-layer-mask");
				n->m_Mask.name = mask.value("name", "Inline Layer Mask");
				n->m_Mask.defaultWeight = mask.value("defaultWeight", 0.0f);
				n->m_Mask.explicitWeights = mask.value("explicitWeights", std::unordered_map<std::string, float>{});
				if(mask.contains("explicitChannelWeights"))
				{
					if(!mask["explicitChannelWeights"].is_object())throw std::invalid_argument("Channel mask must be an object");
					for(const auto& item:mask["explicitChannelWeights"].items())
					{
						if(item.key().empty() || !item.value().is_array() || item.value().size()!=3)throw std::invalid_argument("Invalid channel mask");
						glm::vec3 weights;
						for(int axis=0;axis<3;++axis)
						{
							weights[axis]=item.value()[axis].get<float>();
							if(!std::isfinite(weights[axis]) || weights[axis]<0 || weights[axis]>1)throw std::invalid_argument("Invalid channel weight");
						}
						n->m_Mask.explicitChannelWeights[item.key()]=weights;
					}
				}
				if (mask.contains("branchRules"))
					for (const auto& r : mask["branchRules"])
					{
						RequireOnlyFields(r, { "id", "mode", "rootBone", "includeDescendants",
							"maxDepth", "rootWeight", "endWeight", "falloff" });
						VansBoneMaskBranchRule rule;
						rule.id = r.value("id", "inline-rule");
						const std::string mode = r.value("mode", "include");
						if (mode == "exclude") rule.mode = VansBoneMaskRuleMode::Exclude;
						else if (mode == "include") rule.mode = VansBoneMaskRuleMode::Include;
						else throw std::invalid_argument("Unknown inline Bone Mask rule mode: " + mode);
						rule.rootBone = r.value("rootBone", "");
						rule.includeDescendants = r.value("includeDescendants", true);
						rule.maxDepth = r.value("maxDepth", -1);
						rule.rootWeight = r.value("rootWeight", 1.0f);
						rule.endWeight = r.value("endWeight", 1.0f);
						const std::string falloff = r.value("falloff", "constant");
						if (falloff == "smoothStep") rule.falloff = VansBoneMaskFalloff::SmoothStep;
						else if (falloff == "linear") rule.falloff = VansBoneMaskFalloff::Linear;
						else if (falloff == "constant") rule.falloff = VansBoneMaskFalloff::Constant;
						else throw std::invalid_argument("Unknown inline Bone Mask falloff: " + falloff);
						n->m_Mask.branchRules.push_back(std::move(rule));
					}
			}
			break;
		}
		case VansAnimGraphNodeType::PoseCheckpoint:
		{
			RequireOnlyFields(props, { "checkpoint", "bones" });
			auto* n = static_cast<AnimGraphPoseCheckpointNode*>(node);
			n->m_CheckpointId = props.at("checkpoint").get<std::string>();
			n->m_Bones = props.at("bones").get<std::vector<std::string>>();
			break;
		}
		case VansAnimGraphNodeType::TargetPoseInput:
			RequireOnlyFields(props, {});
			break;
		case VansAnimGraphNodeType::Goal:
			RequireOnlyFields(props, { "goal" });
			DeserializeGoal(props.at("goal"), static_cast<AnimGraphGoalNode*>(node)->m_Goal); break;
		case VansAnimGraphNodeType::AimConstraint:
		{
			RequireOnlyFields(props, { "chain", "target", "yawLimitDegrees",
				"pitchLimitDegrees", "targetHalfLife", "maxAngularSpeedDegrees", "weight",
				"mode", "directionParameter", "directionWeightParameter", "directionIsWorldSpace", "pivotBone",
				"geometryBone", "muzzleLocal", "barrelLocal", "targetIsWorldSpace" });
			auto* n = static_cast<AnimGraphAimConstraintNode*>(node);
			n->m_TargetIsWorldSpace = props.value("targetIsWorldSpace",false);
			const auto mode = props.at("mode").get<std::string>();
			if (mode == "lookAtPoint") n->m_Settings.mode = VansAimConstraintMode::LookAtPoint;
			else if (mode == "lookAtDirection") n->m_Settings.mode = VansAimConstraintMode::LookAtDirection;
			else if (mode == "pitchOffset") n->m_Settings.mode = VansAimConstraintMode::PitchOffset;
			else if (mode == "weaponRay") n->m_Settings.mode = VansAimConstraintMode::WeaponRay;
			else throw std::invalid_argument("Invalid Aim Constraint mode");
			if (n->m_Settings.mode == VansAimConstraintMode::WeaponRay)
			{
				n->m_GeometryBone = props.at("geometryBone").get<std::string>();
				const auto& muzzle = props.at("muzzleLocal"); const auto& barrel = props.at("barrelLocal");
				if (!muzzle.is_array() || muzzle.size()!=3 || !barrel.is_array() || barrel.size()!=3)
					throw std::invalid_argument("Weapon geometry vectors must contain exactly three numbers");
				n->m_Settings.muzzleLocal = {muzzle.at(0).get<float>(),muzzle.at(1).get<float>(),muzzle.at(2).get<float>()};
				n->m_Settings.barrelLocal = {barrel.at(0).get<float>(),barrel.at(1).get<float>(),barrel.at(2).get<float>()};
			}
			else if (props.contains("geometryBone") || props.contains("muzzleLocal") || props.contains("barrelLocal"))
				throw std::invalid_argument("Weapon geometry fields require weaponRay mode");
			n->m_DirectionParameter = props.at("directionParameter").get<std::string>();
			n->m_DirectionWeightParameter = props.at("directionWeightParameter").get<std::string>();
			n->m_DirectionIsWorldSpace = props.at("directionIsWorldSpace").get<bool>();
			n->m_PivotBone = props.at("pivotBone").get<std::string>();
			n->m_ChainId = props.at("chain").get<std::string>();
			DeserializeGoal(props.at("target"), n->m_Target);
			const auto& yaw = props.at("yawLimitDegrees");
			const auto& pitch = props.at("pitchLimitDegrees");
			n->m_Settings.yawLimitDegrees = { yaw.at(0).get<float>(), yaw.at(1).get<float>() };
			n->m_Settings.pitchLimitDegrees = { pitch.at(0).get<float>(), pitch.at(1).get<float>() };
			n->m_TargetHalfLife = props.at("targetHalfLife").get<float>();
			n->m_Settings.maxAngularSpeedDegrees = props.at("maxAngularSpeedDegrees").get<float>();
			n->m_Settings.weight = props.at("weight").get<float>();
			break;
		}
		case VansAnimGraphNodeType::Grounding:
		{
			RequireOnlyFields(props, { "contacts", "plantSignal", "weight", "query", "plant", "alignment", "pelvis" });
			auto& s = static_cast<AnimGraphGroundingNode*>(node)->m_Settings;
			s.contacts = props.at("contacts").get<std::vector<std::string>>();
			s.plantSignal = props.at("plantSignal").get<std::string>();
			s.weight = props.at("weight").get<float>();
			const auto& query = props.at("query");
			RequireOnlyFields(query, { "profile", "startDistanceAgainstApproach",
				"endDistanceAlongApproach", "maxStepUp", "maxStepDown", "maxSlopeDegrees",
				"maxPlaneResidual", "maxNormalDeviationDegrees" });
			s.query.profile = query.at("profile").get<std::string>();
			s.query.startDistanceAgainstApproach = query.at("startDistanceAgainstApproach").get<float>();
			s.query.endDistanceAlongApproach = query.at("endDistanceAlongApproach").get<float>();
			s.query.maxStepUp = query.at("maxStepUp").get<float>();
			s.query.maxStepDown = query.at("maxStepDown").get<float>();
			s.query.maxSlopeDegrees = query.at("maxSlopeDegrees").get<float>();
			s.query.maxPlaneResidual = query.at("maxPlaneResidual").get<float>();
			s.query.maxNormalDeviationDegrees = query.at("maxNormalDeviationDegrees").get<float>();
			const auto& plant = props.at("plant");
			RequireOnlyFields(plant, { "lockEnabled", "enterPhase", "exitPhase",
				"unplantDistance", "replantDistance", "unplantAngleDegrees",
				"replantAngleDegrees", "pivot", "weightHalfLife" });
			s.plant.lockEnabled = plant.at("lockEnabled").get<bool>();
			s.plant.enterPhase = plant.at("enterPhase").get<float>();
			s.plant.exitPhase = plant.at("exitPhase").get<float>();
			s.plant.unplantDistance = plant.at("unplantDistance").get<float>();
			s.plant.replantDistance = plant.at("replantDistance").get<float>();
			s.plant.unplantAngleDegrees = plant.at("unplantAngleDegrees").get<float>();
			s.plant.replantAngleDegrees = plant.at("replantAngleDegrees").get<float>();
			s.plant.pivot = StringToPlantPivot(plant.at("pivot").get<std::string>());
			s.plant.weightHalfLife = plant.at("weightHalfLife").get<float>();
			const auto& alignment = props.at("alignment");
			RequireOnlyFields(alignment, { "fullContactHeight", "contactFadeHeight",
				"normalHalfLife", "rotationWeight" });
			s.alignment.fullContactHeight = alignment.at("fullContactHeight").get<float>();
			s.alignment.contactFadeHeight = alignment.at("contactFadeHeight").get<float>();
			s.alignment.normalHalfLife = alignment.at("normalHalfLife").get<float>();
			s.alignment.rotationWeight = alignment.at("rotationWeight").get<float>();
			const auto& pelvis = props.at("pelvis");
			RequireOnlyFields(pelvis, { "maxUpOffset", "maxDownOffset", "maxHorizontalOffset", "halfLife" });
			s.pelvis.maxUpOffset = pelvis.at("maxUpOffset").get<float>();
			s.pelvis.maxDownOffset = pelvis.at("maxDownOffset").get<float>();
			s.pelvis.maxHorizontalOffset = pelvis.at("maxHorizontalOffset").get<float>();
			s.pelvis.halfLife = pelvis.at("halfLife").get<float>();
			break;
		}
		case VansAnimGraphNodeType::LimbIK:
		{
			RequireOnlyFields(props, { "chains", "tipRotationMode", "positionTolerance",
				"weight", "commitClampedPose", "linearPoseBlend" });
			auto* n = static_cast<AnimGraphLimbIKNode*>(node);
			n->m_ChainIds = props.at("chains").get<std::vector<std::string>>();
			const std::string mode = props.at("tipRotationMode").get<std::string>();
			if (mode == "preserveInput")
				n->m_Settings.tipRotationMode = VansLimbTipRotationMode::PreserveInput;
			else if (mode == "followChain")
				n->m_Settings.tipRotationMode = VansLimbTipRotationMode::FollowChain;
			else if (mode == "matchGoal")
				n->m_Settings.tipRotationMode = VansLimbTipRotationMode::MatchGoal;
			else
				throw std::invalid_argument("Unknown Limb IK tip rotation mode: " + mode);
			n->m_Settings.positionTolerance = props.at("positionTolerance").get<float>();
			n->m_Settings.weight = props.at("weight").get<float>();
			n->m_Settings.commitClampedPose = props.at("commitClampedPose").get<bool>();
			n->m_Settings.linearPoseBlend = props.value("linearPoseBlend", false);
			break;
		}
		case VansAnimGraphNodeType::SplineIK:
		{
			RequireOnlyFields(props, {"profile", "controlPoints", "weight", "rollDegrees", "startTwistDegrees",
				"endTwistDegrees", "positionTolerance", "weightParameter", "rollParameter", "startTwistParameter", "endTwistParameter"});
			auto& n = *static_cast<AnimGraphSplineIKNode*>(node);
			n.m_SplineChainId = props.at("profile").get<std::string>();
			const auto& points = props.at("controlPoints");
			if (!points.is_array()) throw std::invalid_argument("Spline controlPoints must be an array");
			n.m_ControlPoints.clear();
			for (const auto& value : points)
			{ VansGraphGoalDefinition point; DeserializeGoal(value, point); n.m_ControlPoints.push_back(std::move(point)); }
			n.m_Settings.weight = props.at("weight").get<float>();
			n.m_Settings.rollDegrees = props.at("rollDegrees").get<float>();
			n.m_Settings.startTwistDegrees = props.at("startTwistDegrees").get<float>();
			n.m_Settings.endTwistDegrees = props.at("endTwistDegrees").get<float>();
			n.m_Settings.positionTolerance = props.at("positionTolerance").get<float>();
			n.m_WeightParameter = props.at("weightParameter").get<std::string>();
			n.m_RollParameter = props.at("rollParameter").get<std::string>();
			n.m_StartTwistParameter = props.at("startTwistParameter").get<std::string>();
			n.m_EndTwistParameter = props.at("endTwistParameter").get<std::string>();
			break;
		}
		case VansAnimGraphNodeType::RotationDistribution:
			RequireOnlyFields(props, {"profile"});
			static_cast<AnimGraphRotationDistributionNode*>(node)->m_RotationProfileId = props.at("profile").get<std::string>();
			break;
		case VansAnimGraphNodeType::ChainIK:
		{
			RequireOnlyFields(props, { "chains", "maxIterations", "positionTolerance",
				"weight", "commitClampedPose" });
			auto* n = static_cast<AnimGraphChainIKNode*>(node);
			n->m_ChainIds = props.at("chains").get<std::vector<std::string>>();
			n->m_Settings.maxIterations = props.at("maxIterations").get<int>();
			n->m_Settings.positionTolerance = props.at("positionTolerance").get<float>();
			n->m_Settings.weight = props.at("weight").get<float>();
			n->m_Settings.commitClampedPose = props.at("commitClampedPose").get<bool>();
			break;
		}
		default:
			throw std::invalid_argument("Unknown animation graph node type");
		}
	}

	void VansAnimGraph::SerializeToJsonObject(nlohmann::json& outJson) const
	{
		outJson = nlohmann::json::object();

		// 节点数组
		nlohmann::json nodesJson = nlohmann::json::array();
		std::vector<const VansAnimGraphNode*> sortedNodes;
		sortedNodes.reserve(m_Nodes.size());
		for (const auto& [id, node] : m_Nodes)
			sortedNodes.push_back(node.get());
		std::sort(sortedNodes.begin(), sortedNodes.end(),
			[](const VansAnimGraphNode* lhs, const VansAnimGraphNode* rhs)
			{
				return lhs->GetNodeId() < rhs->GetNodeId();
			});
		for (const VansAnimGraphNode* node : sortedNodes)
		{
			nlohmann::json nj;
			nj["id"]       = node->GetNodeId();
			nj["type"]     = VansAnimGraphNode::TypeToString(node->GetType());
			nj["name"]     = node->GetName();
			nj["posX"]     = node->m_EditorLayout.x;
			nj["posY"]     = node->m_EditorLayout.y;
			nj["properties"] = SerializeNodeProperties(node);
			nodesJson.push_back(nj);
		}
		outJson["nodes"] = nodesJson;

		// 连线数组
		nlohmann::json linksJson = nlohmann::json::array();
		std::vector<AnimGraphLink> sortedLinks = m_Links;
		std::sort(sortedLinks.begin(), sortedLinks.end(),
			[](const AnimGraphLink& lhs, const AnimGraphLink& rhs)
			{
				if (lhs.toNodeId != rhs.toNodeId) return lhs.toNodeId < rhs.toNodeId;
				if (lhs.toPinIndex != rhs.toPinIndex) return lhs.toPinIndex < rhs.toPinIndex;
				if (lhs.fromNodeId != rhs.fromNodeId) return lhs.fromNodeId < rhs.fromNodeId;
				if (lhs.fromPinIndex != rhs.fromPinIndex) return lhs.fromPinIndex < rhs.fromPinIndex;
				return lhs.linkId < rhs.linkId;
			});
		for (const auto& link : sortedLinks)
		{
			linksJson.push_back({
				{ "id",       link.linkId },
				{ "fromNode", link.fromNodeId },
				{ "fromPin",  link.fromPinIndex },
				{ "toNode",   link.toNodeId },
				{ "toPin",    link.toPinIndex }
			});
		}
		outJson["links"] = linksJson;
	}

	std::unique_ptr<VansAnimGraph> VansAnimGraph::DeserializeFromJsonObject(const nlohmann::json& j)
	{
		if (!j.is_object() || !j.contains("nodes") || !j["nodes"].is_array()
		    || !j.contains("links") || !j["links"].is_array())
			return nullptr;
		for (const auto& item : j.items())
		{
			if (item.key() != "nodes" && item.key() != "links")
				return nullptr;
		}

		auto graph = std::make_unique<VansAnimGraph>();
		int maxNodeId = 0;
		int maxLinkId = 0;
		int outputCount = 0;
		int entryCount = 0;
		std::unordered_set<int> nodeIds;
		std::unordered_set<int> linkIds;

		try
		{
			for (const auto& nj : j["nodes"])
			{
				if (!nj.is_object() || !nj.contains("id") || !nj["id"].is_number_integer()
				    || !nj.contains("type") || !nj["type"].is_string()
				    || !nj.contains("properties") || !nj["properties"].is_object())
					return nullptr;
				RequireOnlyFields(nj, { "id", "type", "name", "posX", "posY", "properties" });

				const int nodeId = nj["id"].get<int>();
				if (nodeId <= 0 || !nodeIds.insert(nodeId).second)
					return nullptr;

				auto node = CreateNodeByTypeName(nj["type"].get<std::string>());
				if (!node)
					return nullptr;
				node->m_NodeId = nodeId;
				if (nj.contains("name")) node->SetName(nj["name"].get<std::string>());
				if (nj.contains("posX")) node->m_EditorLayout.x = nj["posX"].get<float>();
				if (nj.contains("posY")) node->m_EditorLayout.y = nj["posY"].get<float>();
				DeserializeNodeProperties(node.get(), nj["properties"]);

				if (node->GetType() == VansAnimGraphNodeType::Entry)
				{
					++entryCount;
					graph->m_EntryNodeId = nodeId;
				}
				else if (node->GetType() == VansAnimGraphNodeType::Output)
				{
					++outputCount;
					graph->m_OutputNodeId = nodeId;
				}

				maxNodeId = (std::max)(maxNodeId, nodeId);
				graph->m_Nodes.emplace(nodeId, std::move(node));
			}
			if (outputCount != 1 || entryCount > 1)
				return nullptr;

			for (const auto& lj : j["links"])
			{
				if (!lj.is_object()
				    || !lj.contains("id") || !lj["id"].is_number_integer()
				    || !lj.contains("fromNode") || !lj["fromNode"].is_number_integer()
				    || !lj.contains("fromPin") || !lj["fromPin"].is_number_integer()
				    || !lj.contains("toNode") || !lj["toNode"].is_number_integer()
				    || !lj.contains("toPin") || !lj["toPin"].is_number_integer())
					return nullptr;
				RequireOnlyFields(lj, { "id", "fromNode", "fromPin", "toNode", "toPin" });

				const int linkId = lj["id"].get<int>();
				if (linkId <= 0 || !linkIds.insert(linkId).second)
					return nullptr;
				const int addedLinkId = graph->AddLink(
					lj["fromNode"].get<int>(), lj["fromPin"].get<int>(),
					lj["toNode"].get<int>(), lj["toPin"].get<int>());
				if (addedLinkId < 0)
					return nullptr;
				graph->m_Links.back().linkId = linkId;
				maxLinkId = (std::max)(maxLinkId, linkId);
			}

			if (!graph->GetInputNode(graph->m_OutputNodeId, 0))
				return nullptr;
		}
		catch (const std::exception&)
		{
			return nullptr;
		}

		graph->m_NextNodeId = maxNodeId + 1;
		graph->m_NextLinkId = maxLinkId + 1;

		return graph;
	}

}
