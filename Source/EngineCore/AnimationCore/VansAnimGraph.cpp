#include <set>
#include "VansAnimGraph.h"
#include "VansAnimGraphPlayback.h"
#include "VansAnimationController.h"
#include "VansAnimationSampler.h"
#include "VansAnimationLayer.h"
#include "VansPoseMath.h"
#include "MotionMatching/VansMotionMatching.h"
#include <../../GLM/gtc/constants.hpp>
#include <../../GLM/gtc/quaternion.hpp>
#include <../../GLM/gtc/matrix_transform.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <../../GLM/gtx/quaternion.hpp>
#include <../../GLM/gtx/matrix_decompose.hpp>
#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <unordered_map>
#include <unordered_set>

namespace VansGraphics
{
	using AnimGraphDetail::PlaybackPlaceholder;
	using AnimGraphDetail::RequiresStagedPlayback;
	using AnimGraphDetail::MapLoopMarkerTime;
	namespace
	{
		float EvaluateTransitionAlpha(const std::vector<AnimatorTransitionCurveKey>& curve, float progress)
		{
			if (curve.empty()) return std::clamp(progress, 0.0f, 1.0f);
			if (progress <= curve.front().time) return std::clamp(curve.front().value, 0.0f, 1.0f);
			if (progress >= curve.back().time) return std::clamp(curve.back().value, 0.0f, 1.0f);
			for (size_t i = 1; i < curve.size(); ++i)
			{
				const auto& a = curve[i - 1]; const auto& b = curve[i];
				if (progress > b.time) continue;
				const float span = b.time - a.time, t = (progress - a.time) / span;
				return std::clamp((2*t*t*t - 3*t*t + 1)*a.value + (t*t*t - 2*t*t + t)*span*a.leaveTangent
					+ (-2*t*t*t + 3*t*t)*b.value + (t*t*t - t*t)*span*b.arriveTangent, 0.0f, 1.0f);
			}
			return progress;
		}
	}
	float VansAnimGraphStateMachineRuntimeState::GetStateWeight(const std::string& name) const
	{
		if (activeTransitions.empty()) return currentStateName == name ? 1.0f : 0.0f;
		float weight = 0;
		for (size_t i = 0; i < activeTransitions.size(); ++i)
		{
			const auto& transition = activeTransitions[i];
			if (i > 0) weight *= 1 - transition.alpha;
			else if (transition.previousStateName == name) weight += 1 - transition.alpha;
			if (transition.nextStateName == name) weight += transition.alpha;
		}
		return std::clamp(weight, 0.0f, 1.0f);
	}
	bool VansAnimGraphMotionMatchingPort::Evaluate(
		float deltaTime,
		const Skeleton& skeleton,
		const std::unordered_map<std::string, VansAnimationClip>& clips,
		const std::unordered_map<std::string, AnimatorParameter>& parameters,
		const Vans::VansCharacterTrajectory* trajectory,
		VansPosePayload& outPayload) const
	{
		return m_Runtime && m_Runtime->Update(
			deltaTime, skeleton, clips, parameters, trajectory, outPayload);
	}

	AnimGraphPose VansAnimGraphNode::EvaluateInputPose(
		VansAnimGraphInstance& instance,
		int nodeId,
		int inputPinIndex,
		const AnimGraphContext& ctx, float weight)
	{
		return instance.EvaluateInput(nodeId, inputPinIndex, ctx, weight);
	}

	AnimGraphPose VansAnimGraphNode::EvaluateNodePose(
		VansAnimGraphInstance& instance,
		int nodeId,
		const AnimGraphContext& ctx, int parentId, float weight)
	{
		return instance.EvaluateWeightedNode(parentId, nodeId, weight, ctx);
	}

	VansAnimGraphClipRuntimeState& VansAnimGraphNode::ResolveClipState(
		VansAnimGraphInstance& instance, int nodeId)
	{
		return instance.GetClipState(nodeId);
	}

	VansAnimGraphStateMachineRuntimeState&
	VansAnimGraphNode::ResolveStateMachineState(
		VansAnimGraphInstance& instance,
		int nodeId,
		const AnimGraphStateMachineNode& definition)
	{
		return instance.GetStateMachineState(nodeId, definition);
	}

	void VansAnimGraphNode::StoreCachedPose(
		VansAnimGraphInstance& instance,
		const std::string& name,
		const AnimGraphPose& pose)
	{
		instance.SetCachedPose(name, pose);
	}

	const AnimGraphPose* VansAnimGraphNode::ResolveCachedPose(
		const VansAnimGraphInstance& instance,
		const std::string& name)
	{
		return instance.FindCachedPose(name);
	}

	AnimGraphPose VansAnimGraphNode::AppendProceduralPose(
		VansAnimGraphInstance& instance,
		int nodeId,
		const AnimGraphContext& ctx)
	{
		AnimGraphPose pose = instance.EvaluateInput(nodeId, 0, ctx);
		if (pose.valid)
			pose.proceduralNodeIds.push_back(nodeId);
		return pose;
	}

	// ═════════════════════════════════════════════════════════════
	//  工具函数
	// ═════════════════════════════════════════════════════════════

	// ═════════════════════════════════════════════════════════════
	//  节点类型名称映射
	// ═════════════════════════════════════════════════════════════

	const char* VansAnimGraphNode::TypeToString(VansAnimGraphNodeType type)
	{
		return VansAnimGraphNodeTypeName(type);
	}

	// ═════════════════════════════════════════════════════════════
	//  EntryNode
	// ═════════════════════════════════════════════════════════════

	AnimGraphEntryNode::AnimGraphEntryNode()
	{
		m_Type = VansAnimGraphNodeType::Entry;
		m_Name = "Entry";
	}

	std::vector<AnimGraphPin> AnimGraphEntryNode::GetPins() const
	{
		// Entry 只有一个 Output Pin（连接到图中的第一个处理节点）
		return { { 0, "Out", AnimGraphPinType::Pose, AnimGraphPinKind::Output } };
	}

	AnimGraphPose AnimGraphEntryNode::Evaluate(const AnimGraphContext& ctx,
	                                           VansAnimGraphInstance& instance) const
	{
		// Entry 不产生数据，返回空 Pose
		return {};
	}

	// ═════════════════════════════════════════════════════════════
	//  OutputNode
	// ═════════════════════════════════════════════════════════════

	AnimGraphOutputNode::AnimGraphOutputNode()
	{
		m_Type = VansAnimGraphNodeType::Output;
		m_Name = "Output";
	}

	std::vector<AnimGraphPin> AnimGraphOutputNode::GetPins() const
	{
		// Output 只有一个 Input Pin（接收最终 Pose）
		return { { 0, "In", AnimGraphPinType::Pose, AnimGraphPinKind::Input } };
	}

	AnimGraphPose AnimGraphOutputNode::Evaluate(const AnimGraphContext& ctx,
	                                            VansAnimGraphInstance& instance) const
	{
		return EvaluateInputPose(instance, m_NodeId, 0, ctx);
	}

	// ═════════════════════════════════════════════════════════════
	//  ClipNode
	// ═════════════════════════════════════════════════════════════

	AnimGraphClipNode::AnimGraphClipNode()
	{
		m_Type = VansAnimGraphNodeType::Clip;
		m_Name = "Clip";
	}

	std::vector<AnimGraphPin> AnimGraphClipNode::GetPins() const
	{
		// 只有一个 Output Pin（输出采样后的 Pose）
		return { { 0, "Pose", AnimGraphPinType::Pose, AnimGraphPinKind::Output } };
	}

	bool AnimGraphClipNode::ResolveLoop(const AnimGraphContext& ctx) const
	{
		if (!m_LoopParameter.empty() && ctx.parameters)
		{
			const auto found = ctx.parameters->find(m_LoopParameter);
			if (found != ctx.parameters->end() && found->second.type == AnimatorParamType::Bool)
				return found->second.boolVal;
		}
		return m_Loop;
	}

	void AnimGraphClipNode::AdvancePlayback(VansAnimGraphClipRuntimeState& clock, float deltaTime,
	                                       const AnimGraphContext& ctx, bool normalizeTime) const
	{
		const bool loop = ResolveLoop(ctx);
		float duration = 0;
		if (ctx.clips && (normalizeTime || !m_LoopParameter.empty() || clock.startPositionPending))
		{
			const auto found = ctx.clips->find(m_ClipName);
			if (found != ctx.clips->end()) duration = found->second.duration;
		}
		if (clock.startPositionPending)
		{
			clock.currentTime = std::clamp(m_StartPosition, 0.0f, duration);
			clock.previousTime = clock.currentTime;
			clock.startPositionPending = false;
		}
		if (HasExplicitSampleTime()) return;
		// 上一轮可跨越多个循环；先按上一帧循环语义恢复相位，再应用本帧开关。
		if ((normalizeTime || !m_LoopParameter.empty()) && duration > 0
			&& (m_LoopParameter.empty() || clock.currentTime < 0 || clock.currentTime > duration))
			clock.currentTime = VansAnimationSampler::ResolveSampleTime(clock.currentTime, 0, duration,
				m_LoopParameter.empty() ? loop : clock.looping);
		clock.previousTime = clock.currentTime;
		clock.currentTime += deltaTime * m_Speed;
		if ((normalizeTime || !m_LoopParameter.empty()) && !loop && duration > 0)
			clock.currentTime = std::clamp(clock.currentTime, 0.0f, duration);
		clock.looping = loop;
	}

	AnimGraphPose AnimGraphClipNode::Evaluate(const AnimGraphContext& ctx,
	                                          VansAnimGraphInstance& instance) const
	{
		if (ctx.preparePlayback) return PlaybackPlaceholder();
		AnimGraphPose pose;
		if (!ctx.clips || !ctx.skeleton) return pose;
		auto it = ctx.clips->find(m_ClipName);
		if (it == ctx.clips->end()) return pose;
		VansAnimGraphClipRuntimeState& runtime = ResolveClipState(instance, m_NodeId);
		bool firstExternalSample = !runtime.externalSampleInitialized;
		if(!m_SampleEpochParameter.empty())
		{
			if(!ctx.parameters)return pose;
			const auto epoch=ctx.parameters->find(m_SampleEpochParameter);
			if(epoch==ctx.parameters->end() || epoch->second.type!=AnimatorParamType::Int)return pose;
			firstExternalSample=firstExternalSample || epoch->second.intVal!=runtime.externalEpoch;
			runtime.externalEpoch=epoch->second.intVal;
		}
		if (runtime.startPositionPending) AdvancePlayback(runtime, 0, ctx);
		VansAnimationSampleRequest request;
		request.previousTime = runtime.previousTime;
		request.currentTime = runtime.currentTime;
		request.loop = ResolveLoop(ctx);
		// 可切换循环播放器保留恰好到达末帧的姿态；仅越过端点才回绕。
		if (!m_LoopParameter.empty() && request.currentTime == it->second.duration)
			request.loop = false;
		if (HasExplicitSampleTime())
		{
			float sampleTime = m_SampleTime;
			if (!m_SampleTimeParameter.empty())
			{
				if (!ctx.parameters) return pose;
				const auto parameter = ctx.parameters->find(m_SampleTimeParameter);
				if (parameter == ctx.parameters->end()
					|| parameter->second.type != AnimatorParamType::Float
					|| !std::isfinite(parameter->second.floatVal)) return pose;
				sampleTime = parameter->second.floatVal;
			}
			request.currentTime = m_SampleTimeOutputs && ResolveLoop(ctx)
				? std::max(0.0f, sampleTime) : std::clamp(sampleTime, 0.0f, it->second.duration);
			request.previousTime = m_SampleTimeOutputs && !firstExternalSample ? runtime.currentTime : request.currentTime;
			if(m_SampleFromZeroOnEpoch && firstExternalSample)request.previousTime=0;
			request.loop = m_SampleTimeOutputs && ResolveLoop(ctx);
			runtime.previousTime = request.previousTime;
			runtime.currentTime = request.currentTime;
			runtime.externalSampleInitialized = true;
		}
		request.sourceNodeId = static_cast<std::uint64_t>(m_NodeId);
		request.extractRootMotion = ctx.extractRootMotion && m_RootMotion && (!HasExplicitSampleTime() || m_SampleTimeOutputs);
		request.rootMotionReferenceSpace=m_RootMotionReferenceSpace;
		if (ctx.characterMotionRootOnly)
		{
			pose.valid=true;
			pose.rootMotion=VansAnimationSampler::ExtractRootMotion(it->second,*ctx.skeleton,request);
			return pose;
		}
		VansAnimationSampler::Sample(it->second, *ctx.skeleton, request, pose);
		if (m_AdditiveReferenceTime >= 0)
		{
			const auto referenceClip = m_AdditiveReferenceClip.empty() ? it : ctx.clips->find(m_AdditiveReferenceClip);
			if (referenceClip == ctx.clips->end()) return {};
			AnimGraphPose reference; VansAnimationSampleRequest referenceRequest;
			referenceRequest.previousTime=referenceRequest.currentTime=std::clamp(m_AdditiveReferenceTime,0.0f,referenceClip->second.duration);
			referenceRequest.loop=false;
			referenceRequest.extractRootMotion=false;
			VansAnimationSampler::Sample(referenceClip->second,*ctx.skeleton,referenceRequest,reference);
			if (!pose.valid || !reference.valid || !VansPoseMath::MakeAdditiveDeltaPose(pose.localPose,reference.localPose,*ctx.skeleton,m_AdditiveMode)) return {};
			for (const auto& curve : reference.curves) if (curve.present)
			{
				auto found=std::find_if(pose.curves.begin(),pose.curves.end(),[&](const auto& c){return c.id==curve.id;});
				if (found==pose.curves.end()) pose.curves.push_back({curve.id,curve.name,-curve.value,true});
				else found->value-=curve.value;
			}
		}
		if (!m_RootMotion || (HasExplicitSampleTime() && !m_SampleTimeOutputs))
			pose.rootMotion = {};
		if (HasExplicitSampleTime() && !m_SampleTimeOutputs)
			pose.events.clear();
		return pose;
	}

	// ═════════════════════════════════════════════════════════════
	//  BlendNode
	// ═════════════════════════════════════════════════════════════

	AnimGraphBlendNode::AnimGraphBlendNode()
	{
		m_Type = VansAnimGraphNodeType::Blend;
		m_Name = "Blend";
	}

	std::vector<AnimGraphPin> AnimGraphBlendNode::GetPins() const
	{
		return {
			{ 0, "Pose A",  AnimGraphPinType::Pose, AnimGraphPinKind::Input },
			{ 1, "Pose B",  AnimGraphPinType::Pose, AnimGraphPinKind::Input },
			{ 0, "Result",  AnimGraphPinType::Pose, AnimGraphPinKind::Output }
		};
	}

	AnimGraphPose AnimGraphBlendNode::Evaluate(const AnimGraphContext& ctx,
	                                           VansAnimGraphInstance& instance) const
	{

		// 确定 alpha
		float alpha = m_FixedAlpha;
		if (m_UseParam && ctx.parameters)
		{
			auto it = ctx.parameters->find(m_ParamName);
			if (it != ctx.parameters->end() && it->second.type == AnimatorParamType::Float)
				alpha = it->second.floatVal;
		}

		if (m_MapAlpha)
			alpha = m_AlphaOutMin + (alpha-m_AlphaInMin)/(m_AlphaInMax-m_AlphaInMin)*(m_AlphaOutMax-m_AlphaOutMin);
		if (m_InterpolateAlpha)
		{
			auto& history = instance.m_BlendAlphaStates[m_NodeId];
			if (!ctx.stagedPlayback || ctx.preparePlayback)
			{
				// UE先保存未钳制的映射/插值结果，最终权重才钳制；首次更新直接采用输入。
				if (history.initialized)
				{
					const float speed = alpha >= history.value ? m_AlphaSpeedIncreasing : m_AlphaSpeedDecreasing;
					const float distance = alpha-history.value;
					const float dt = ctx.inputDeltaTime >= 0 ? ctx.inputDeltaTime : ctx.deltaTime;
					if (speed > 0 && distance*distance >= 1.e-8f)
						alpha = history.value + distance*std::clamp(dt*speed, 0.0f, 1.0f);
				}
				history = {true, alpha};
			}
			alpha = history.value;
		}
		alpha = std::clamp(alpha, 0.0f, 1.0f);
		AnimGraphPose poseA = EvaluateInputPose(instance, m_NodeId, 0, ctx, 1-alpha);
		AnimGraphPose poseB = EvaluateInputPose(instance, m_NodeId, 1, ctx, std::clamp(alpha, 0.0f, 1.0f));
		if (ctx.preparePlayback) return PlaybackPlaceholder();
		if (!poseA.valid) return poseB;
		if (!poseB.valid) return poseA;
		if (m_LinearRotationBlend)
			return VansAnimationLayerMixer::BlendWeighted({poseA, poseB}, {1-alpha, alpha});
		return VansAnimationLayerMixer::BlendOverride(poseA, poseB, alpha);
	}

	// ═════════════════════════════════════════════════════════════
	//  Blend1DNode
	// ═════════════════════════════════════════════════════════════

	AnimGraphBlend1DNode::AnimGraphBlend1DNode()
	{
		m_Type = VansAnimGraphNodeType::Blend1D;
		m_Name = "Blend1D";
	}

	std::vector<AnimGraphPin> AnimGraphBlend1DNode::GetPins() const
	{
		std::vector<AnimGraphPin> pins;
		// N 个输入 Pose Pin
		for (int i = 0; i < static_cast<int>(m_Thresholds.size()); ++i)
		{
			pins.push_back({
				i,
				"Pose " + std::to_string(i),
				AnimGraphPinType::Pose,
				AnimGraphPinKind::Input
			});
		}
		// 1 个输出 Pose Pin
		pins.push_back({ 0, "Result", AnimGraphPinType::Pose, AnimGraphPinKind::Output });
		return pins;
	}

	AnimGraphPose AnimGraphBlend1DNode::Evaluate(const AnimGraphContext& ctx,
	                                             VansAnimGraphInstance& instance) const
	{
		if (m_Thresholds.empty()) return {};

		// 获取参数值
		float paramValue = 0.0f;
		if (ctx.parameters)
		{
			auto it = ctx.parameters->find(m_ParamName);
			if (it != ctx.parameters->end() && it->second.type == AnimatorParamType::Float)
				paramValue = it->second.floatVal;
		}

		int count = static_cast<int>(m_Thresholds.size());
		if (count == 1)
		{
			// 只有一个入口，直接输出
			return EvaluateInputPose(instance, m_NodeId, 0, ctx);
		}

		// 找到 paramValue 落在哪两个阈值之间
		if (paramValue <= m_Thresholds.front())
		{
			return EvaluateInputPose(instance, m_NodeId, 0, ctx);
		}
		if (paramValue >= m_Thresholds.back())
		{
			return EvaluateInputPose(instance, m_NodeId, count - 1, ctx);
		}

		for (int i = 0; i < count - 1; ++i)
		{
			if (paramValue >= m_Thresholds[i] && paramValue <= m_Thresholds[i + 1])
			{
				float range = m_Thresholds[i + 1] - m_Thresholds[i];
				float alpha = (range > 0.0001f)
					? (paramValue - m_Thresholds[i]) / range
					: 0.0f;

				AnimGraphPose poseA = EvaluateInputPose(instance, m_NodeId, i, ctx, 1-alpha);
				AnimGraphPose poseB = EvaluateInputPose(instance, m_NodeId, i + 1, ctx, alpha);
				if (ctx.preparePlayback) return PlaybackPlaceholder();

				if (!poseA.valid) return poseB;
				if (!poseB.valid) return poseA;

				return VansAnimationLayerMixer::BlendOverride(poseA, poseB, alpha);
			}
		}

		return {};
	}

	// ═════════════════════════════════════════════════════════════
	//  BlendSpace2DNode
	// ═════════════════════════════════════════════════════════════

	float VansAnimGraphInputFilterState::Update(float input, float deltaTime, float duration)
	{
		if (window != duration) { *this = {}; window = duration; }
		if (window <= 0) return output = input;
		if (deltaTime <= 0.0001f) return output;
		time += deltaTime;
		if (samples.empty()) samples.resize(10);
		for (auto& sample : samples) if (time - sample.time > window) sample.time = 0;
		std::size_t slot = writeIndex;
		if (samples[slot].time > 0)
		{
			for (std::size_t offset = 0; offset < samples.size(); ++offset)
			{
				const auto candidate = (writeIndex + offset) % samples.size();
				if (samples[candidate].time <= 0) { slot = candidate; break; }
			}
			if (samples[slot].time > 0) { slot = samples.size(); samples.resize(slot + 5); }
		}
		samples[slot] = { input, time };
		writeIndex = (slot + 1) % samples.size();
		float sum = 0, total = 0;
		for (const auto& sample : samples)
		{
			if (sample.time <= 0) continue;
			const float age = (time - sample.time) / window;
			const float weight = 1 - age*age*age;
			if (weight > 0) { sum += weight*sample.value; total += weight; }
		}
		return output = total > 0 ? sum/total : 0;
	}

	AnimGraphBlendSpace2DNode::AnimGraphBlendSpace2DNode()
	{
		m_Type = VansAnimGraphNodeType::BlendSpace2D;
		m_Name = "BlendSpace2D";
	}
	bool AnimGraphBlendSpace2DNode::ValidateSampleGrid(std::string& error) const
	{
		const auto& grid=m_SampleGrid;
		if(!grid.IsEnabled())return true;
		bool valid=!m_BilinearGrid && grid.columns>=2 && grid.rows>=2 && grid.columns<=128 && grid.rows<=128
			&& grid.cells.size()==size_t(grid.columns)*size_t(grid.rows)
			&& std::isfinite(grid.minX) && std::isfinite(grid.maxX) && grid.maxX>grid.minX
			&& std::isfinite(grid.minY) && std::isfinite(grid.maxY) && grid.maxY>grid.minY;
		for(const auto& cell:grid.cells)
		{
			float sum=0;std::unordered_set<int> indices;
			valid=valid && !cell.empty() && cell.size()<=3;
			for(const auto& influence:cell)
			{
				valid=valid && influence.sampleIndex>=0 && influence.sampleIndex<static_cast<int>(m_Samples.size())
					&& std::isfinite(influence.weight) && influence.weight>=0 && indices.insert(influence.sampleIndex).second;
				sum+=influence.weight;
			}
			valid=valid && std::abs(sum-1)<=1e-4f;
		}
		if(!valid)error="BlendSpace sample grid requires finite bounds, 2..128 rows/columns and normalized cells of at most three distinct samples";
		return valid;
	}

	std::vector<AnimGraphPin> AnimGraphBlendSpace2DNode::GetPins() const
	{
		std::vector<AnimGraphPin> pins;
		for (int index = 0; index < static_cast<int>(m_Samples.size()); ++index)
			pins.push_back({ index, "Pose " + std::to_string(index),
				AnimGraphPinType::Pose, AnimGraphPinKind::Input });
		pins.push_back({ 0, "Result", AnimGraphPinType::Pose, AnimGraphPinKind::Output });
		return pins;
	}

	bool AnimGraphBlendSpace2DNode::SynchronizeSampleTimes(const AnimGraphContext& ctx,
		VansAnimGraphInstance& instance, const VansAnimationFrameVector<float>& weights, bool allowMarkers) const
	{
		if (!ctx.clips || !std::isfinite(ctx.deltaTime)) return false;
		auto& runtime = instance.m_BlendSpaceStates[m_NodeId];
		VansAnimationFrameVector<const AnimGraphClipNode*> nodes;
		VansAnimationFrameVector<const VansAnimationClip*> clips;
		int leader = -1, firstMarked = -1;
		bool compatibleMarkers = true;
		float length = 0;
		for (int i = 0; i < static_cast<int>(weights.size()); ++i)
		{
			const auto* input = instance.m_Definition.GetInputNode(m_NodeId, i);
			if (!input || input->GetType() != VansAnimGraphNodeType::Clip) return false;
			const auto* node = static_cast<const AnimGraphClipNode*>(input);
			const auto found = ctx.clips->find(node->m_ClipName);
			if (found == ctx.clips->end() || !std::isfinite(found->second.duration) || found->second.duration <= 0) return false;
			nodes.push_back(node); clips.push_back(&found->second);
			length += weights[i] * found->second.duration / (node->m_Speed != 0 ? node->m_Speed : 1);
			if (!found->second.syncMarkers.empty())
			{
				if (firstMarked < 0) firstMarked = i;
				float ignored;
				compatibleMarkers = compatibleMarkers && MapLoopMarkerTime(*clips[firstMarked], found->second, 0, ignored);
				if (weights[i] > 0 && (leader < 0 || weights[i] > weights[leader])) leader = i;
			}
		}
		if (!compatibleMarkers || !allowMarkers) leader = -1;
		if (!runtime.playbackInitialized)
		{
			runtime.normalizedTime = m_StartPosition;
			runtime.playbackInitialized = true;
		}
		const float previousPhase = runtime.normalizedTime;
		float previous = previousPhase, current = previousPhase;
		if (leader >= 0)
		{
			const int leaderId = nodes[leader]->GetNodeId();
			previous = previousPhase * clips[leader]->duration;
			if (runtime.markerLeader >= 0 && runtime.markerLeader < static_cast<int>(nodes.size()))
			{
				if (std::find(runtime.activeSamples.begin(), runtime.activeSamples.end(), leader) != runtime.activeSamples.end())
					previous = instance.GetClipState(leaderId).currentTime;
				else
				{
					const int old = runtime.markerLeader;
					if (!MapLoopMarkerTime(*clips[old], *clips[leader], instance.GetClipState(nodes[old]->GetNodeId()).currentTime, previous)) return false;
				}
			}
			previous = VansAnimationSampler::ResolveSampleTime(previous, 0, clips[leader]->duration, true);
			current = previous + ctx.deltaTime * nodes[leader]->m_Speed;
			runtime.normalizedTime = VansAnimationSampler::ResolveSampleTime(current, 0, clips[leader]->duration, true) / clips[leader]->duration;
		}
		else
		{
			if (length <= 0) return false;
			current = previous + ctx.deltaTime / length;
			runtime.normalizedTime = VansAnimationSampler::ResolveSampleTime(current, 0, 1, true);
		}
		runtime.activeSamples.clear();
		for (int i = 0; i < static_cast<int>(weights.size()); ++i)
		{
			if (weights[i] <= 0) continue;
			auto& clock = instance.GetClipState(nodes[i]->GetNodeId());
			if (leader >= 0 && !clips[i]->syncMarkers.empty())
			{
				if (!MapLoopMarkerTime(*clips[leader], *clips[i], previous, clock.previousTime)
					|| !MapLoopMarkerTime(*clips[leader], *clips[i], current, clock.currentTime)) return false;
			}
			else
			{
				clock.previousTime = (leader >= 0 ? previousPhase : previous) * clips[i]->duration;
				clock.currentTime = (leader >= 0 ? current/clips[leader]->duration : current) * clips[i]->duration;
			}
			clock.startPositionPending = false;
			runtime.activeSamples.push_back(i);
		}
		runtime.markerLeader = leader;
		return true;
	}

	AnimGraphPose AnimGraphBlendSpace2DNode::Evaluate(const AnimGraphContext& ctx,
	                                                  VansAnimGraphInstance& instance) const
	{
		const int count = static_cast<int>(m_Samples.size());
		if (count <= 0)
			return {};
		float x = 0.0f;
		float y = 0.0f;
		if (ctx.parameters)
		{
			auto readFloat = [&](const std::string& name, float& value)
			{
				auto found = ctx.parameters->find(name);
				if (found != ctx.parameters->end() && found->second.type == AnimatorParamType::Float)
					value = found->second.floatVal;
			};
			readFloat(m_XParamName, x);
			readFloat(m_YParamName, y);
		}
		if (m_CubicFilterWindowX > 0 || m_CubicFilterWindowY > 0)
		{
			auto& filter = instance.m_BlendSpaceStates[m_NodeId];
			const float dt = ctx.inputDeltaTime >= 0 ? ctx.inputDeltaTime : ctx.deltaTime;
			x = filter.x.Update(x, ctx.stagedPlayback && !ctx.preparePlayback ? 0 : dt, m_CubicFilterWindowX);
			y = filter.y.Update(y, ctx.stagedPlayback && !ctx.preparePlayback ? 0 : dt, m_CubicFilterWindowY);
		}
		if (m_BilinearGrid || m_SampleGrid.IsEnabled())
		{
			VansAnimationFrameVector<AnimGraphPose> poses;
			VansAnimationFrameVector<float> weights;
			VansAnimationFrameVector<float> sampleWeights(static_cast<size_t>(count),0);
			VansAnimationFrameVector<int> order;
			if(m_SampleGrid.IsEnabled())
			{
				const auto& grid=m_SampleGrid;
				if(!std::isfinite(x)||!std::isfinite(y))return {};
				const float gx=(std::clamp(x,grid.minX,grid.maxX)-grid.minX)/(grid.maxX-grid.minX)*(grid.columns-1);
				const float gy=(std::clamp(y,grid.minY,grid.maxY)-grid.minY)/(grid.maxY-grid.minY)*(grid.rows-1);
				const int ix=static_cast<int>(gx),iy=static_cast<int>(gy);
				const float tx=gx-ix,ty=gy-iy;
				// 行优先读取左下/右下/左上/右上，零权重条目也保留首次出现顺序。
				for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx)
				{
					if(ix+dx>=grid.columns || iy+dy>=grid.rows)continue;
					const float w=(dx?tx:1-tx)*(dy?ty:1-ty);
					for(const auto& entry:grid.cells[size_t(iy+dy)*grid.columns+ix+dx])
					{
						if(std::find(order.begin(),order.end(),entry.sampleIndex)==order.end())order.push_back(entry.sampleIndex);
						sampleWeights[entry.sampleIndex]+=entry.weight*w;
					}
				}
				// 明确的选择排序保证相等权重的交换顺序；四个三角网格点至多产生十二个候选。
				for(int end=static_cast<int>(order.size())-1;end>0;--end)
				{
					int smallest=0;
					for(int i=1;i<=end;++i)if(sampleWeights[order[smallest]]>sampleWeights[order[i]])smallest=i;
					std::swap(order[smallest],order[end]);
				}
				float sum=0;
				for(int i:order){if(sampleWeights[i]<.00001f)sampleWeights[i]=0;sum+=sampleWeights[i];}
				if(sum<=0)return {};
				for(float& w:sampleWeights)w/=sum;
			}
			else
			{
			if (count != 4) return {};
			float minX = m_Samples[0].x, maxX = minX, minY = m_Samples[0].y, maxY = minY;
			for (const auto& sample : m_Samples)
			{
				minX = std::min(minX, sample.x); maxX = std::max(maxX, sample.x);
				minY = std::min(minY, sample.y); maxY = std::max(maxY, sample.y);
			}
			if (maxX <= minX || maxY <= minY) return {};
			x = std::clamp((x - minX)/(maxX - minX), 0.0f, 1.0f);
			y = std::clamp((y - minY)/(maxY - minY), 0.0f, 1.0f);
			for (int i = 0; i < count; ++i)
			{
				const float weight = (m_Samples[i].x == minX ? 1-x : x) * (m_Samples[i].y == minY ? 1-y : y);
				sampleWeights[i]=weight > 0.00001f ? weight : 0;
				order.push_back(i);
			}
			}
			if (m_SynchronizeSamples)
			{
				const float sum = std::accumulate(sampleWeights.begin(), sampleWeights.end(), 0.0f);
				if (sum <= 0) return {};
				if(!m_SampleGrid.IsEnabled())for (float& weight : sampleWeights) weight /= sum;
				if (ctx.preparePlayback)
				{
					instance.m_PreparedSampleWeights[m_NodeId].assign(sampleWeights.begin(), sampleWeights.end());
					return PlaybackPlaceholder();
				}
				if (!ctx.stagedPlayback && !SynchronizeSampleTimes(ctx, instance, sampleWeights)) return {};
				if(!m_SampleGrid.IsEnabled())std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return sampleWeights[a] > sampleWeights[b]; });
			}
			for (int i : order)
			{
				const float weight = sampleWeights[i];
				if (weight <= 0) continue;
				auto pose = EvaluateInputPose(instance, m_NodeId, i, ctx, weight);
				if (!pose.valid) return {};
				// 同步资产播放器只从最高权重样本生成通知，避免四个样本重复触发脚步。
				if (m_SynchronizeSamples)
				{
					if (i != order.front()) pose.events.clear();
					else for (auto& event : pose.events) event.weight /= weight;
				}
				poses.push_back(std::move(pose)); weights.push_back(weight);
			}
			return ctx.preparePlayback ? PlaybackPlaceholder() : VansAnimationLayerMixer::BlendWeighted(poses, weights);
		}

		std::vector<float> weights(static_cast<size_t>(count), 0.0f);
		constexpr float epsilon = 1.0e-5f;
		for (int i = 0; i < count; ++i)
		{
			const float dx = x - m_Samples[static_cast<size_t>(i)].x;
			const float dy = y - m_Samples[static_cast<size_t>(i)].y;
			if (dx * dx + dy * dy <= epsilon * epsilon)
			{
				weights[static_cast<size_t>(i)] = 1.0f;
				break;
			}
		}

		bool exact = false;
		for (float weight : weights)
			if (weight > 0.0f) { exact = true; break; }
		if (!exact && count >= 2)
		{
			// 共线采样是通用的一维 BlendSpace：只混合投影位置两侧的样本。
			// 三角形退化时使用反距离权重会错误地混入更远的姿态。
			int first = 0, last = 0;
			float spanSquared = 0.0f;
			for (int a = 0; a < count; ++a)
				for (int b = a + 1; b < count; ++b)
				{
					const float dx = m_Samples[b].x - m_Samples[a].x;
					const float dy = m_Samples[b].y - m_Samples[a].y;
					const float distanceSquared = dx * dx + dy * dy;
					if (distanceSquared > spanSquared)
					{ first = a; last = b; spanSquared = distanceSquared; }
				}
			if (spanSquared > epsilon * epsilon)
			{
				const auto& begin = m_Samples[first];
				const auto& end = m_Samples[last];
				const float vx = end.x - begin.x, vy = end.y - begin.y;
				bool collinear = true;
				std::vector<std::pair<float, int>> positions;
				positions.reserve(static_cast<size_t>(count));
				for (int i = 0; i < count; ++i)
				{
					const float px = m_Samples[i].x - begin.x;
					const float py = m_Samples[i].y - begin.y;
					if (std::abs(vx * py - vy * px) > epsilon * std::sqrt(spanSquared))
						collinear = false;
					positions.emplace_back((px * vx + py * vy) / spanSquared, i);
				}
				std::sort(positions.begin(), positions.end());
				for (int i = 1; i < count; ++i)
					if (positions[i].first - positions[i - 1].first <= epsilon)
						collinear = false;
				if (collinear)
				{
					const float projected = ((x - begin.x) * vx + (y - begin.y) * vy) / spanSquared;
					if (projected <= positions.front().first)
						weights[positions.front().second] = 1.0f;
					else if (projected >= positions.back().first)
						weights[positions.back().second] = 1.0f;
					else
					{
						const auto upper = std::upper_bound(positions.begin(), positions.end(), projected,
							[](float value, const std::pair<float, int>& item) { return value < item.first; });
						const auto lower = upper - 1;
						const float alpha = (projected - lower->first) / (upper->first - lower->first);
						weights[lower->second] = 1.0f - alpha;
						weights[upper->second] = alpha;
					}
					exact = true;
				}
			}
		}
		if (!exact)
		{
			// 先找包含当前参数的采样三角形，顺序稳定且与资产保存顺序无关。
			for (int a = 0; a < count && !exact; ++a)
				for (int b = a + 1; b < count && !exact; ++b)
					for (int c = b + 1; c < count && !exact; ++c)
					{
						const auto& pa = m_Samples[static_cast<size_t>(a)];
						const auto& pb = m_Samples[static_cast<size_t>(b)];
						const auto& pc = m_Samples[static_cast<size_t>(c)];
						const float denominator = (pb.y - pc.y) * (pa.x - pc.x)
							+ (pc.x - pb.x) * (pa.y - pc.y);
						if (std::abs(denominator) <= epsilon)
							continue;
						const float wa = ((pb.y - pc.y) * (x - pc.x)
							+ (pc.x - pb.x) * (y - pc.y)) / denominator;
						const float wb = ((pc.y - pa.y) * (x - pc.x)
							+ (pa.x - pc.x) * (y - pc.y)) / denominator;
						const float wc = 1.0f - wa - wb;
						if (wa >= -epsilon && wb >= -epsilon && wc >= -epsilon)
						{
							weights[static_cast<size_t>(a)] = std::max(0.0f, wa);
							weights[static_cast<size_t>(b)] = std::max(0.0f, wb);
							weights[static_cast<size_t>(c)] = std::max(0.0f, wc);
							exact = true;
						}
					}
		}
		if (!exact)
		{
			// 参数在网格外：取最近的最多三个点，使用反距离权重，避免突然跳到单个样本。
			std::vector<int> order(static_cast<size_t>(count));
			std::iota(order.begin(), order.end(), 0);
			std::stable_sort(order.begin(), order.end(), [&](int lhs, int rhs)
			{
				const auto& a = m_Samples[static_cast<size_t>(lhs)];
				const auto& b = m_Samples[static_cast<size_t>(rhs)];
				const float da = (x - a.x) * (x - a.x) + (y - a.y) * (y - a.y);
				const float db = (x - b.x) * (x - b.x) + (y - b.y) * (y - b.y);
				return da < db;
			});
			const int selected = std::min(3, count);
			for (int rank = 0; rank < selected; ++rank)
			{
				const auto& sample = m_Samples[static_cast<size_t>(order[static_cast<size_t>(rank)])];
				const float distanceSquared = (x - sample.x) * (x - sample.x)
					+ (y - sample.y) * (y - sample.y);
				weights[static_cast<size_t>(order[static_cast<size_t>(rank)])] =
					1.0f / std::max(distanceSquared, epsilon * epsilon);
			}
		}

		float totalWeight = 0.0f;
		for (float weight : weights) totalWeight += weight;
		if (totalWeight <= epsilon)
			return {};
		AnimGraphPose result;
		float accumulated = 0.0f;
		for (int index = 0; index < count; ++index)
		{
			if (weights[static_cast<size_t>(index)] <= epsilon)
				continue;
			AnimGraphPose pose = EvaluateInputPose(instance, m_NodeId, index, ctx, weights[index]/totalWeight);
			if (!pose.valid)
				continue;
			const float normalizedWeight = weights[static_cast<size_t>(index)] / totalWeight;
			if (ctx.preparePlayback) { result = PlaybackPlaceholder(); continue; }
			if (!result.valid)
			{
				result = std::move(pose);
				accumulated = normalizedWeight;
				continue;
			}
			const float alpha = normalizedWeight / std::max(accumulated + normalizedWeight, epsilon);
			result = VansAnimationLayerMixer::BlendOverride(result, pose, alpha);
			accumulated += normalizedWeight;
		}
		return result;
	}

	// ═════════════════════════════════════════════════════════════
	//  IfConditionNode
	// ═════════════════════════════════════════════════════════════

	AnimGraphModifyCurveNode::AnimGraphModifyCurveNode()
	{
		m_Type = VansAnimGraphNodeType::ModifyCurve;
		m_Name = "ModifyCurve";
	}

	std::vector<AnimGraphPin> AnimGraphModifyCurveNode::GetPins() const
	{
		return {{0,"Pose",AnimGraphPinType::Pose,AnimGraphPinKind::Input},
			{0,"Result",AnimGraphPinType::Pose,AnimGraphPinKind::Output}};
	}

	AnimGraphPose AnimGraphModifyCurveNode::Evaluate(const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{
		auto pose=EvaluateInputPose(instance,m_NodeId,0,ctx);
		if (ctx.preparePlayback || !pose.valid) return pose;
		auto read=[&](const std::string& parameter,float fixed,float& value)
		{
			value=fixed;
			if (!parameter.empty())
			{
				if (!ctx.parameters) return false;
				const auto found=ctx.parameters->find(parameter);
				if (found==ctx.parameters->end() || found->second.type!=AnimatorParamType::Float) return false;
				value=found->second.floatVal;
			}
			return std::isfinite(value);
		};
		float alpha;
		if (!read(m_AlphaParameter,m_Alpha,alpha)) return {};
		alpha=std::clamp(alpha,0.0f,1.0f);
		for (const auto& curve:m_Curves)
		{
			float value;
			if (!read(curve.parameter,curve.value,value)) return {};
			const auto id=VansAnimationStableId(curve.name);
			auto found=std::find_if(pose.curves.begin(),pose.curves.end(),[&](const auto& sample){return sample.id==id;});
			const float current=found!=pose.curves.end() && found->present ? found->value : 0;
			if (m_Mode==VansCurveModifyMode::Scale) value*=current;
			else if (m_Mode!=VansCurveModifyMode::Blend) return {};
			const float result=current+(value-current)*alpha;
			if (found==pose.curves.end()) pose.curves.push_back({id,curve.name,result,true});
			else {found->value=result;found->present=true;}
		}
		return pose;
	}

	AnimGraphComponentBoneScaleNode::AnimGraphComponentBoneScaleNode()
	{
		m_Type = VansAnimGraphNodeType::ComponentBoneScale;
		m_Name = "ComponentBoneScale";
	}

	AnimGraphComponentBoneTransformNode::AnimGraphComponentBoneTransformNode()
	{
		m_Type = VansAnimGraphNodeType::ComponentBoneTransform;
		m_Name = "ComponentBoneTransform";
	}

	std::vector<AnimGraphPin> AnimGraphComponentBoneTransformNode::GetPins() const
	{
		return {{0,"Pose",AnimGraphPinType::Pose,AnimGraphPinKind::Input},
			{0,"Result",AnimGraphPinType::Pose,AnimGraphPinKind::Output}};
	}

	AnimGraphPose AnimGraphComponentBoneTransformNode::Evaluate(const AnimGraphContext& ctx,
		VansAnimGraphInstance& instance) const
	{
		return AppendProceduralPose(instance,m_NodeId,ctx);
	}

	std::vector<AnimGraphPin> AnimGraphComponentBoneScaleNode::GetPins() const
	{
		return {{0,"Pose",AnimGraphPinType::Pose,AnimGraphPinKind::Input},
			{0,"Result",AnimGraphPinType::Pose,AnimGraphPinKind::Output}};
	}

	AnimGraphPose AnimGraphComponentBoneScaleNode::Evaluate(const AnimGraphContext& ctx,
		VansAnimGraphInstance& instance) const
	{
		auto pose=EvaluateInputPose(instance,m_NodeId,0,ctx);
		if(ctx.preparePlayback || !pose.valid) return pose;
		if(!ctx.skeleton || pose.localPose.size()!=ctx.skeleton->bones.size())return {};
		const auto bone=ctx.skeleton->boneNameToIndex.find(m_BoneName);
		if(bone==ctx.skeleton->boneNameToIndex.end())return pose;
		float alpha=m_Alpha;
		if(!m_AlphaParameter.empty())
		{
			if(!ctx.parameters)return {};
			const auto parameter=ctx.parameters->find(m_AlphaParameter);
			if(parameter==ctx.parameters->end() || parameter->second.type!=AnimatorParamType::Float)return {};
			alpha=parameter->second.floatVal;
		}
		if(!std::isfinite(alpha))return {};
		alpha=std::clamp(alpha,0.0f,1.0f);
		if(alpha<=0)return pose;
		VansAnimationFrameVector<glm::mat4> component;
		if(!VansPoseMath::BuildModelTransforms(pose.localPose,*ctx.skeleton,component))return {};
		const size_t index=static_cast<size_t>(bone->second);
		VansBoneTransform original;
		if(!VansPoseMath::TryDecompose(component[index],original))return {};
		auto modified=original;
		modified.scale*=m_Scale;
		const glm::mat4 blended=VansPoseMath::BlendTransforms(component[index],
			VansPoseMath::Compose(modified),alpha);
		const int parent=ctx.skeleton->bones[index].parentIndex;
		const glm::mat4 local=parent<0?blended:glm::inverse(component[static_cast<size_t>(parent)])*blended;
		VansBoneTransform result;
		if(!VansPoseMath::TryDecompose(local,result))return {};
		pose.localPose[index]=result;
		return pose;
	}

	AnimGraphMultiWayBlendNode::AnimGraphMultiWayBlendNode()
	{
		m_Type = VansAnimGraphNodeType::MultiWayBlend;
		m_Name = "MultiWayBlend";
	}

	std::vector<AnimGraphPin> AnimGraphMultiWayBlendNode::GetPins() const
	{
		std::vector<AnimGraphPin> pins;
		for (int i = 0; i < static_cast<int>(m_WeightParameters.size()); ++i)
			pins.push_back({ i, "Pose " + std::to_string(i), AnimGraphPinType::Pose, AnimGraphPinKind::Input });
		pins.push_back({ 0, "Result", AnimGraphPinType::Pose, AnimGraphPinKind::Output });
		return pins;
	}

	AnimGraphPose AnimGraphMultiWayBlendNode::Evaluate(const AnimGraphContext& ctx,
		VansAnimGraphInstance& instance) const
	{
		VansAnimationFrameVector<float> desired(m_WeightParameters.size(), 0.0f);
		float total = 0.0f;
		for (size_t i = 0; i < desired.size(); ++i)
		{
			if (!ctx.parameters) continue;
			auto found = ctx.parameters->find(m_WeightParameters[i]);
			if (found != ctx.parameters->end() && found->second.type == AnimatorParamType::Float
				&& std::isfinite(found->second.floatVal))
				desired[i] = std::max(0.0f, found->second.floatVal);
			total += desired[i];
		}
		constexpr float relevantWeight = 0.00001f;
		if (total <= relevantWeight)
		{
			if (ctx.preparePlayback) return PlaybackPlaceholder();
			AnimGraphPose reference;
			if (ctx.skeleton)
			{
				VansAnimationLayerMixer::BuildBindPose(*ctx.skeleton, reference.localPose);
				reference.valid = true;
			}
			return reference;
		}
		VansAnimationFrameVector<AnimGraphPose> poses;
		VansAnimationFrameVector<float> weights;
		poses.reserve(desired.size()); weights.reserve(desired.size());
		for (size_t i = 0; i < desired.size(); ++i)
		{
			const float weight = desired[i] / total;
			if (weight <= relevantWeight) continue;
			auto pose = EvaluateInputPose(instance, m_NodeId, static_cast<int>(i), ctx, weight);
			if (!pose.valid) return {};
			poses.push_back(std::move(pose)); weights.push_back(weight);
		}
		return ctx.preparePlayback ? PlaybackPlaceholder() : VansAnimationLayerMixer::BlendWeighted(poses, weights);
	}

	AnimGraphIfConditionNode::AnimGraphIfConditionNode()
	{
		m_Type = VansAnimGraphNodeType::IfCondition;
		m_Name = "IfCondition";
	}

	std::vector<AnimGraphPin> AnimGraphIfConditionNode::GetPins() const
	{
		return {
			{ 0, "True",   AnimGraphPinType::Pose, AnimGraphPinKind::Input },
			{ 1, "False",  AnimGraphPinType::Pose, AnimGraphPinKind::Input },
			{ 0, "Result", AnimGraphPinType::Pose, AnimGraphPinKind::Output }
		};
	}

	AnimGraphPose AnimGraphIfConditionNode::Evaluate(const AnimGraphContext& ctx,
	                                                 VansAnimGraphInstance& instance) const
	{
		bool condResult = false;

		if (ctx.parameters)
		{
			auto it = ctx.parameters->find(m_ParamName);
			if (it != ctx.parameters->end())
			{
				const AnimatorParameter& param = it->second;
				switch (param.type)
				{
				case AnimatorParamType::Float:
				{
					float a = param.floatVal;
					float b = m_FloatVal;
					switch (m_CompareOp)
					{
					case CompareOp::Greater:      condResult = a > b;  break;
					case CompareOp::Less:         condResult = a < b;  break;
					case CompareOp::Equal:        condResult = std::abs(a - b) < 0.0001f; break;
					case CompareOp::NotEqual:     condResult = std::abs(a - b) >= 0.0001f; break;
					case CompareOp::GreaterEqual: condResult = a >= b; break;
					case CompareOp::LessEqual:    condResult = a <= b; break;
					case CompareOp::AbsGreaterEqual: condResult = std::abs(a) >= b; break;
					case CompareOp::AbsLess:          condResult = std::abs(a) < b; break;
					}
					break;
				}
				case AnimatorParamType::Bool:
				case AnimatorParamType::Trigger:
					condResult = (m_CompareOp == CompareOp::Equal)
						? (param.boolVal == m_BoolVal)
						: (param.boolVal != m_BoolVal);
					break;
				case AnimatorParamType::Int:
				{
					int a = param.intVal;
					int b = m_IntVal;
					switch (m_CompareOp)
					{
					case CompareOp::Greater:      condResult = a > b;  break;
					case CompareOp::Less:         condResult = a < b;  break;
					case CompareOp::Equal:        condResult = a == b; break;
					case CompareOp::NotEqual:     condResult = a != b; break;
					case CompareOp::GreaterEqual: condResult = a >= b; break;
					case CompareOp::LessEqual:    condResult = a <= b; break;
					}
					break;
				}
				}
			}
		}

		int pinIndex = condResult ? 0 : 1;
		return EvaluateInputPose(instance, m_NodeId, pinIndex, ctx);
	}

	// ═════════════════════════════════════════════════════════════
	//  SwitchNode
	// ═════════════════════════════════════════════════════════════

	AnimGraphSwitchNode::AnimGraphSwitchNode()
	{
		m_Type = VansAnimGraphNodeType::Switch;
		m_Name = "Switch";
	}

	std::vector<AnimGraphPin> AnimGraphSwitchNode::GetPins() const
	{
		std::vector<AnimGraphPin> pins;
		for (int i = 0; i < m_CaseCount; ++i)
		{
			pins.push_back({
				i,
				"Case " + std::to_string(i),
				AnimGraphPinType::Pose,
				AnimGraphPinKind::Input
			});
		}
		pins.push_back({ 0, "Result", AnimGraphPinType::Pose, AnimGraphPinKind::Output });
		return pins;
	}

	AnimGraphPose AnimGraphSwitchNode::Evaluate(const AnimGraphContext& ctx,
	                                            VansAnimGraphInstance& instance) const
	{
		int selectedCase = 0;
		if (ctx.parameters)
		{
			auto it = ctx.parameters->find(m_ParamName);
			if (it != ctx.parameters->end() && it->second.type == AnimatorParamType::Int)
				selectedCase = it->second.intVal;
		}

		// clamp 到有效范围
		selectedCase = std::clamp(selectedCase, 0, m_CaseCount - 1);

		return EvaluateInputPose(instance, m_NodeId, selectedCase, ctx);
	}

	AnimGraphBlendListByEnumNode::AnimGraphBlendListByEnumNode()
	{
		m_Type = VansAnimGraphNodeType::BlendListByEnum;
		m_Name = "Blend List By Enum";
	}

	std::vector<AnimGraphPin> AnimGraphBlendListByEnumNode::GetPins() const
	{
		std::vector<AnimGraphPin> pins;
		pins.push_back({ 0, "Default", AnimGraphPinType::Pose, AnimGraphPinKind::Input });
		for (int index = 0; index < static_cast<int>(m_EnumValues.size()); ++index)
			pins.push_back({ index + 1, "Enum " + std::to_string(m_EnumValues[index]),
				AnimGraphPinType::Pose, AnimGraphPinKind::Input });
		pins.push_back({ 0, "Result", AnimGraphPinType::Pose, AnimGraphPinKind::Output });
		return pins;
	}

	AnimGraphPose AnimGraphBlendListByEnumNode::Evaluate(
		const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{
		const std::size_t count = m_EnumValues.size() + 1;
		if (count < 2 || m_BlendTimes.size() != count) return {};
		int value = 0;
		if (ctx.parameters)
			if (const auto it = ctx.parameters->find(m_ParamName);
				it != ctx.parameters->end() && it->second.type == AnimatorParamType::Int)
				value = it->second.intVal;
		int selected = 0;
		for (std::size_t index = 0; index < m_EnumValues.size(); ++index)
			if (m_EnumValues[index] == value) { selected = static_cast<int>(index + 1); break; }

		auto& state = instance.m_EnumBlendStates[m_NodeId];
		if (!ctx.stagedPlayback || ctx.preparePlayback)
		{
			if (state.activeCase < 0 || state.weights.size() != count)
			{
				state.weights.assign(count, 0.0f);
				state.weights[selected] = 1.0f;
				state.startWeights = state.weights;
				state.activeCase = selected;
				state.elapsed = state.duration = 0.0f;
			}
			else
			{
				if (state.activeCase != selected)
				{
					state.startWeights = state.weights;
					state.activeCase = selected;
					state.elapsed = 0.0f;
					// BlendListBase scales the target's authored time by the
					// weight it still needs to gain when switching mid-blend.
					state.duration = m_BlendTimes[selected] * std::clamp(
						1.0f - state.weights[selected], 0.0f, 1.0f);
				}
				state.elapsed = std::min(state.duration,
					state.elapsed + std::max(0.0f, ctx.inputDeltaTime >= 0 ? ctx.inputDeltaTime : ctx.deltaTime));
				const float t = state.duration > 0.0f ? state.elapsed / state.duration : 1.0f;
				const float alpha = m_HermiteCubic ? t * t * (3.0f - 2.0f * t) : t;
				for (std::size_t index = 0; index < count; ++index)
					state.weights[index] = state.startWeights[index] * (1.0f - alpha)
						+ (static_cast<int>(index) == selected ? alpha : 0.0f);
			}
		}

		VansAnimationFrameVector<AnimGraphPose> poses;
		VansAnimationFrameVector<float> weights;
		for (std::size_t index = 0; index < count; ++index)
		{
			const float weight = state.weights[index];
			if (weight <= 1.0e-6f) continue;
			AnimGraphPose pose = EvaluateInputPose(instance, m_NodeId,
				static_cast<int>(index), ctx, weight);
			if (!ctx.preparePlayback && !pose.valid) return {};
			poses.push_back(std::move(pose));
			weights.push_back(weight);
		}
		if (ctx.preparePlayback) return PlaybackPlaceholder();
		if (poses.empty()) return {};
		if (poses.size() == 1) return std::move(poses.front());
		if (poses.size() == 2 && count == 2)
			return VansAnimationLayerMixer::BlendOverride(poses[0], poses[1],
				weights[1] / (weights[0] + weights[1]));
		return VansAnimationLayerMixer::BlendWeighted(poses, weights);
	}

	// ═════════════════════════════════════════════════════════════
	//  AdditiveBlendNode
	// ═════════════════════════════════════════════════════════════

	AnimGraphAdditiveBlendNode::AnimGraphAdditiveBlendNode()
	{
		m_Type = VansAnimGraphNodeType::AdditiveBlend;
		m_Name = "AdditiveBlend";
	}

	std::vector<AnimGraphPin> AnimGraphAdditiveBlendNode::GetPins() const
	{
		return {
			{ 0, "Base",     AnimGraphPinType::Pose, AnimGraphPinKind::Input },
			{ 1, "Additive", AnimGraphPinType::Pose, AnimGraphPinKind::Input },
			{ 0, "Result",   AnimGraphPinType::Pose, AnimGraphPinKind::Output }
		};
	}

	AnimGraphPose AnimGraphAdditiveBlendNode::Evaluate(const AnimGraphContext& ctx,
	                                                   VansAnimGraphInstance& instance) const
	{

		float weight = m_FixedWeight;
		if (m_UseParam && ctx.parameters)
		{
			auto it = ctx.parameters->find(m_ParamName);
			if (it != ctx.parameters->end() && it->second.type == AnimatorParamType::Float)
				weight = it->second.floatVal;
		}

		AnimGraphPose basePose = EvaluateInputPose(instance, m_NodeId, 0, ctx);
		AnimGraphPose additivePose = EvaluateInputPose(instance, m_NodeId, 1, ctx, std::clamp(weight, 0.0f, 1.0f));
		if (ctx.preparePlayback) return PlaybackPlaceholder();
		if (!basePose.valid || !additivePose.valid) return basePose;
		auto result = VansAnimationLayerMixer::ApplyAdditive(basePose, additivePose, weight);
		if(m_UseBoneMask)
		{
			if(!ctx.skeleton || m_AdditiveMode!=VansAdditivePoseMode::LocalSphericalLeft)return {};
			const auto& compiled=instance.ResolveLayeredBlendRuntime(GetNodeId(),m_BoneMask,*ctx.skeleton);
			if(!compiled.mask.valid)return {};
			if(!VansPoseMath::ApplyMaskedLocalDeltaPose(basePose.localPose,additivePose.localPose,compiled.mask,weight,result.localPose))return {};
			return result;
		}
		if (m_AdditiveMode!=VansAdditivePoseMode::LocalSpherical && (!ctx.skeleton || !VansPoseMath::ApplyAdditiveDeltaPose(basePose.localPose,
			additivePose.localPose,weight,*ctx.skeleton,result.localPose,m_AdditiveMode))) return {};
		return result;
	}

	// ═════════════════════════════════════════════════════════════
	//  SpeedScaleNode
	// ═════════════════════════════════════════════════════════════

	AnimGraphInertializationNode::AnimGraphInertializationNode()
	{
		m_Type = VansAnimGraphNodeType::Inertialization;
		m_Name = "Inertialization";
	}

	std::vector<AnimGraphPin> AnimGraphInertializationNode::GetPins() const
	{
		return {{0, "Pose", AnimGraphPinType::Pose, AnimGraphPinKind::Input},
			{0, "Result", AnimGraphPinType::Pose, AnimGraphPinKind::Output}};
	}

	AnimGraphPose AnimGraphInertializationNode::Evaluate(const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{
		auto pose = EvaluateInputPose(instance, m_NodeId, 0, ctx);
		auto& state = instance.m_InertializationStates[m_NodeId];
		if (ctx.preparePlayback) state.deltaTime += std::max(0.0f, ctx.inputDeltaTime);
		else
		{
			if(!m_TriggerParameter.empty() && ctx.parameters)
			{
				const auto trigger=ctx.parameters->find(m_TriggerParameter);
				if(trigger!=ctx.parameters->end() && trigger->second.type==AnimatorParamType::Trigger && trigger->second.boolVal)
				{
					float duration=m_Duration;
					if(!m_DurationParameter.empty())
					{
						const auto parameter=ctx.parameters->find(m_DurationParameter);
						if(parameter!=ctx.parameters->end() && parameter->second.type==AnimatorParamType::Float)duration=parameter->second.floatVal;
					}
					if(std::isfinite(duration) && duration>0)state.requests.push_back(duration);
				}
			}
			state.Evaluate(pose, ctx.ownerWorldTransform, m_TeleportDistance);
		}
		return pose;
	}

	AnimGraphSpeedScaleNode::AnimGraphSpeedScaleNode()
	{
		m_Type = VansAnimGraphNodeType::SpeedScale;
		m_Name = "SpeedScale";
	}

	std::vector<AnimGraphPin> AnimGraphSpeedScaleNode::GetPins() const
	{
		return {
			{ 0, "Pose",   AnimGraphPinType::Pose, AnimGraphPinKind::Input },
			{ 0, "Result", AnimGraphPinType::Pose, AnimGraphPinKind::Output }
		};
	}

	AnimGraphPose AnimGraphSpeedScaleNode::Evaluate(const AnimGraphContext& ctx,
	                                                VansAnimGraphInstance& instance) const
	{
		float speed = m_FixedSpeed;
		if (m_UseParam && ctx.parameters)
		{
			auto parameter = ctx.parameters->find(m_ParamName);
			if (parameter != ctx.parameters->end()
			    && parameter->second.type == AnimatorParamType::Float)
				speed = parameter->second.floatVal;
		}
		AnimGraphContext scaledContext = ctx;
		scaledContext.deltaTime *= speed;
		return EvaluateInputPose(instance, m_NodeId, 0, scaledContext);
	}

	// ═════════════════════════════════════════════════════════════
	//  StateMachineNode
	// ═════════════════════════════════════════════════════════════

	AnimGraphStateMachineNode::AnimGraphStateMachineNode()
	{
		m_Type = VansAnimGraphNodeType::StateMachine;
		m_Name = "StateMachine";
	}

	std::vector<AnimGraphPin> AnimGraphStateMachineNode::GetPins() const
	{
		return { { 0, "Pose", AnimGraphPinType::Pose, AnimGraphPinKind::Output } };
	}

	AnimGraphPose AnimGraphStateMachineNode::Evaluate(const AnimGraphContext& ctx,
	                                                  VansAnimGraphInstance& instance) const
	{
		if (!ctx.clips || !ctx.skeleton)
			return {};

		VansAnimGraphStateMachineRuntimeState& runtime =
			ResolveStateMachineState(instance, m_NodeId, *this);
		auto findState = [this](const std::string& name) -> const AnimatorState*
		{
			for (const AnimatorState& state : m_States)
				if (state.name == name)
					return &state;
			return nullptr;
		};
		auto conditionsPass = [&](const AnimatorTransition& transition)
		{
			for (const TransitionCondition& condition : transition.conditions)
			{
				AnimatorParameter parameter;
				if (condition.source == AnimatorConditionSource::Parameter)
				{
					if (!ctx.parameters) { if (transition.matchAnyCondition) continue; return false; }
					const auto found = ctx.parameters->find(condition.paramName);
					if (found == ctx.parameters->end()) { if (transition.matchAnyCondition) continue; return false; }
					parameter = found->second;
				}
				else
				{
					const int id = condition.machineNodeId < 0 ? m_NodeId : condition.machineNodeId;
					const auto found = instance.m_StateMachineStates.find(id);
					parameter.type = AnimatorParamType::Float;
					parameter.floatVal = found == instance.m_StateMachineStates.end() ? 0.0f :
						(condition.source == AnimatorConditionSource::MachineWeight ? found->second.recordedWeight : found->second.currentStateElapsedTime);
				}
				bool satisfied = false;
				switch (parameter.type)
				{
				case AnimatorParamType::Float:
					switch (condition.op)
					{
					case CompareOp::Greater: satisfied = parameter.floatVal > condition.floatVal; break;
					case CompareOp::Less: satisfied = parameter.floatVal < condition.floatVal; break;
					case CompareOp::Equal: satisfied = condition.source == AnimatorConditionSource::Parameter
						? std::abs(parameter.floatVal - condition.floatVal) < 0.0001f : parameter.floatVal == condition.floatVal; break;
					case CompareOp::NotEqual: satisfied = condition.source == AnimatorConditionSource::Parameter
						? std::abs(parameter.floatVal - condition.floatVal) >= 0.0001f : parameter.floatVal != condition.floatVal; break;
					case CompareOp::GreaterEqual: satisfied = parameter.floatVal >= condition.floatVal; break;
					case CompareOp::LessEqual: satisfied = parameter.floatVal <= condition.floatVal; break;
					case CompareOp::AbsGreaterEqual: satisfied = std::abs(parameter.floatVal) >= condition.floatVal; break;
					case CompareOp::AbsLess: satisfied = std::abs(parameter.floatVal) < condition.floatVal; break;
					}
					break;
				case AnimatorParamType::Bool:
				case AnimatorParamType::Trigger:
					satisfied = condition.op == CompareOp::Equal
						? parameter.boolVal == condition.boolVal
						: parameter.boolVal != condition.boolVal;
					break;
				case AnimatorParamType::Int:
					switch (condition.op)
					{
					case CompareOp::Greater: satisfied = parameter.intVal > condition.intVal; break;
					case CompareOp::Less: satisfied = parameter.intVal < condition.intVal; break;
					case CompareOp::Equal: satisfied = parameter.intVal == condition.intVal; break;
					case CompareOp::NotEqual: satisfied = parameter.intVal != condition.intVal; break;
					case CompareOp::GreaterEqual: satisfied = parameter.intVal >= condition.intVal; break;
					case CompareOp::LessEqual: satisfied = parameter.intVal <= condition.intVal; break;
					}
					break;
				case AnimatorParamType::Vector3:
				case AnimatorParamType::Quaternion:
					return false;
				}
				if (transition.matchAnyCondition && satisfied) return true;
				if (!transition.matchAnyCondition && !satisfied) return false;
			}
			return transition.conditions.empty() || !transition.matchAnyCondition;
		};
		auto startTransition = [&](const AnimatorTransition& transition, float timeAdjustment)
		{
			if (!runtime.activeTransitions.empty())
			{
				const int index = runtime.activeTransitions.back().definitionIndex;
				if (index >= 0 && index < static_cast<int>(m_Transitions.size()))
					instance.QueueStateMachineEvent(m_NodeId, m_Transitions[index].interruptEvent);
			}
			if (const auto* previous = findState(runtime.currentStateName))
				instance.QueueStateMachineEvent(m_NodeId, previous->leftEvent);
			if (const auto* next = findState(transition.toState))
				instance.QueueStateMachineEvent(m_NodeId, next->enteredEvent);
			const float targetWeight = runtime.GetStateWeight(transition.toState);
			VansAnimGraphTransitionRuntimeState active;
			active.definitionIndex = static_cast<int>(&transition - m_Transitions.data());
			active.previousStateName = runtime.currentStateName;
			active.nextStateName = transition.toState;
			active.duration = transition.inertialization ? 0.0f : std::max(0.0f, transition.blendDuration - timeAdjustment) * EvaluateTransitionAlpha(transition.durationScaleCurve, 1.0f - targetWeight);
			active.linearRotationBlend = m_LinearRotationBlend;
			active.blendCurve = transition.blendCurve;
			active.boneBlendFactors = transition.boneBlendFactors;
			if (const auto* previous = findState(runtime.currentStateName); previous && !previous->conduit)
			{
				if (transition.inertialization) runtime.inertialRequests.push_back(std::max(0.0f, transition.blendDuration));
				runtime.activeTransitions.push_back(std::move(active));
				if (!runtime.firstUpdate || !m_SkipFirstUpdateTransition)
					instance.QueueStateMachineEvent(m_NodeId, transition.startEvent);
			}
			runtime.currentStateName = transition.toState;
			runtime.currentStateElapsedTime = 0.0f;
			if (const AnimatorState* target = findState(runtime.currentStateName))
			{
				if (targetWeight <= .00001f || target->alwaysResetOnEntry)
				{
					runtime.stateTimes[target->name] = target->startTime;
					runtime.previousStateTimes[target->name] = target->startTime;
					runtime.relevantClipRemaining.erase(target->name);
					if (ctx.stagedPlayback && target->poseNodeId >= 0)
						instance.InitializeSubgraph(target->poseNodeId);
				}
			}
			if (ctx.parameters)
				for (const TransitionCondition& condition : transition.conditions)
				{
					auto parameter = ctx.parameters->find(condition.paramName);
					if (parameter != ctx.parameters->end() && parameter->second.type == AnimatorParamType::Trigger)
						parameter->second.boolVal = false;
				}
		};

		if (!ctx.synchronizedStateFollower && (!ctx.stagedPlayback || ctx.preparePlayback))
		{
			runtime.inertialRequests.clear();
			if (runtime.firstUpdate)
				if (const auto* initial = findState(runtime.currentStateName))
					instance.QueueStateMachineEvent(m_NodeId, initial->enteredEvent);
			for (int step = 0; step < m_MaxTransitionsPerFrame; ++step)
			{
				std::unordered_set<std::string> visited;
				std::vector<const AnimatorTransition*> path;
				float selectedAdjustment = 0;
				auto select = [&](auto&& self, const std::string& sourceName) -> const AnimatorTransition*
				{
					if (!visited.insert(sourceName).second) return nullptr;
					const auto* source = findState(sourceName);
					if (!source) return nullptr;
					if (!source->entryConditionParameter.empty())
					{
						if (!ctx.parameters) return nullptr;
						const auto parameter = ctx.parameters->find(source->entryConditionParameter);
						if (parameter == ctx.parameters->end() || parameter->second.type != AnimatorParamType::Bool || !parameter->second.boolVal) return nullptr;
					}
					for (const auto& transition : m_Transitions)
					{
						if (transition.fromState != sourceName && (transition.fromState != "*" || source->conduit)) continue;
						// Any State 不重入当前状态，也不能遮住后续显式自身重入。
						if (transition.fromState == "*" && transition.toState == sourceName) continue;
						const auto* target = findState(transition.toState);
						if (!target) continue;
					if (transition.requireSourceFullyBlended && runtime.GetStateWeight(sourceName) < 1.0f) continue;
						float adjustment = 0;
						if (transition.requireRelevantClipFinished || transition.automaticRemainingTime)
						{
							auto remaining = runtime.relevantClipRemaining.find(sourceName);
							if (remaining == runtime.relevantClipRemaining.end()) continue;
							const float triggerTime = transition.automaticRemainingTime && !target->conduit ? transition.blendDuration : 0;
							if (remaining->second > triggerTime) continue;
							if (transition.automaticRemainingTime) adjustment = triggerTime - remaining->second;
						}
						if (transition.hasExitTime)
						{
							const auto clip = ctx.clips->find(source->clipName);
							if (clip != ctx.clips->end() && clip->second.duration > 0
								&& runtime.stateTimes[sourceName] / clip->second.duration < transition.exitTime) continue;
						}
						if (!transition.automaticRemainingTime && !conditionsPass(transition)) continue;
						if (target->conduit)
						{
							if (const auto* result = self(self, target->name)) { path.push_back(&transition); return result; }
						}
						else { selectedAdjustment = adjustment; path.push_back(&transition); return &transition; }
					}
					return nullptr;
				};
				const auto* selected = select(select, runtime.currentStateName);
				// Any State 命中自身时停止；明确的自身重入仍按资产的 reset 规则执行。
				if (!selected || (selected->toState == runtime.currentStateName
					&& selected->fromState != runtime.currentStateName)) break;
				startTransition(*selected, selectedAdjustment);
				if (ctx.parameters) for (const auto* edge : path) for (const auto& condition : edge->conditions)
					if (auto parameter = ctx.parameters->find(condition.paramName); parameter != ctx.parameters->end() && parameter->second.type == AnimatorParamType::Trigger)
						parameter->second.boolVal = false;
			}
		}

		// UE先选择全部过渡，再依次推进过渡并按当时的累计权重更新尚未更新的状态。
		std::vector<std::pair<std::string, float>> updates;
		if (!ctx.stagedPlayback || ctx.preparePlayback)
		{
			if (runtime.firstUpdate && m_SkipFirstUpdateTransition) runtime.activeTransitions.clear();
			runtime.firstUpdate = false;
			if (!ctx.synchronizedStateFollower)
				runtime.currentStateElapsedTime += std::max(0.0f, ctx.inputDeltaTime >= 0 ? ctx.inputDeltaTime : ctx.deltaTime);
			auto schedule = [&](const std::string& name)
			{
				if (std::none_of(updates.begin(), updates.end(), [&](const auto& item) { return item.first == name; }))
					updates.emplace_back(name, runtime.GetStateWeight(name));
			};
			int lastFinished = -1;
			for (size_t i = 0; i < runtime.activeTransitions.size(); ++i)
			{
				auto& active = runtime.activeTransitions[i];
				if (!ctx.synchronizedStateFollower)
				{
					active.elapsedTime += std::max(0.0f, ctx.inputDeltaTime >= 0 ? ctx.inputDeltaTime : ctx.deltaTime);
					const float progress = active.duration <= 0 ? 1 : std::min(1.0f, active.elapsedTime / active.duration);
					active.alpha = EvaluateTransitionAlpha(active.blendCurve, progress);
				}
				if (active.duration <= 0 || active.elapsedTime >= active.duration)
				{
					lastFinished = static_cast<int>(i);
					if (!ctx.synchronizedStateFollower && i + 1 == runtime.activeTransitions.size())
					{
						if (active.definitionIndex >= 0 && active.definitionIndex < static_cast<int>(m_Transitions.size()))
							instance.QueueStateMachineEvent(m_NodeId, m_Transitions[active.definitionIndex].endEvent);
						if (const auto* current = findState(runtime.currentStateName))
							instance.QueueStateMachineEvent(m_NodeId, current->fullyBlendedEvent);
					}
				}
				else { schedule(active.previousStateName); schedule(active.nextStateName); }
			}
			if (lastFinished >= 0) runtime.activeTransitions.erase(runtime.activeTransitions.begin(), runtime.activeTransitions.begin() + lastFinished + 1);
			if (runtime.activeTransitions.empty()) schedule(runtime.currentStateName);
		}
		auto sampleState = [&](const AnimatorState& state, float weight) -> AnimGraphPose
		{
			if (state.conduit)
			{
				if (ctx.preparePlayback) return PlaybackPlaceholder();
				AnimGraphPose pose; VansAnimationLayerMixer::BuildBindPose(*ctx.skeleton, pose.localPose); pose.valid = true; return pose;
			}
			if (ctx.stagedPlayback && weight <= .00001f)
				return ctx.preparePlayback ? PlaybackPlaceholder() : AnimGraphPose{};
			if (state.poseNodeId >= 0)
			{
				// A state may own a complete pose subgraph (BlendSpace,
				// layered pose, or another generic node).  The state machine
				// still owns transition selection/blending; the referenced
				// node owns pose evaluation and curve output.
				AnimGraphContext stateContext = ctx;
				float speed = state.speed;
				if (ctx.parameters && !state.speedParameter.empty())
				{
					auto parameter = ctx.parameters->find(state.speedParameter);
					if (parameter != ctx.parameters->end() && parameter->second.type == AnimatorParamType::Float)
						speed *= parameter->second.floatVal;
				}
				stateContext.deltaTime *= speed;
				return EvaluateNodePose(instance, state.poseNodeId, stateContext, m_NodeId, weight);
			}
			if (!ctx.stagedPlayback || ctx.preparePlayback)
			{
				if (!ctx.synchronizedStateFollower)
				{
					auto clip = ctx.clips->find(state.clipName);
					if (clip != ctx.clips->end())
					{
						float speed = state.speed;
						if (ctx.parameters && !state.speedParameter.empty())
						{
							auto parameter = ctx.parameters->find(state.speedParameter);
							if (parameter != ctx.parameters->end() && parameter->second.type == AnimatorParamType::Float)
								speed *= parameter->second.floatVal;
						}
						float& time = runtime.stateTimes[state.name];
						runtime.previousStateTimes[state.name] = time;
						const float end = state.endTime < 0 ? clip->second.duration : state.endTime;
						if (end <= state.startTime) time = runtime.previousStateTimes[state.name] = state.startTime;
						else
						{
							time += ctx.deltaTime * speed;
							if (!state.loop) time = std::clamp(time, state.startTime, end);
						}
					}
				}
				if (ctx.preparePlayback) return PlaybackPlaceholder();
			}
			AnimGraphPose pose;
			if (state.clipName.empty())
			{
				VansAnimationLayerMixer::BuildBindPose(*ctx.skeleton, pose.localPose);
				pose.valid = true;
				return pose;
			}
			auto clipIt = ctx.clips->find(state.clipName);
			if (clipIt == ctx.clips->end())
				return pose;
			const VansAnimationClip& clip = clipIt->second;
			const float start = state.startTime;
			const float end = state.endTime < 0.0f ? clip.duration : state.endTime;
			VansAnimationSampleRequest request;
			request.previousTime = runtime.previousStateTimes[state.name];
			request.currentTime = runtime.stateTimes[state.name];
			request.startTime = start;
			request.endTime = end;
			request.loop = state.loop;
			request.sourceNodeId = static_cast<std::uint64_t>(m_NodeId);
			request.extractRootMotion = ctx.extractRootMotion && state.rootMotion;
			VansAnimationSampler::Sample(clip, *ctx.skeleton, request, pose);
			if (!state.rootMotion)
				pose.rootMotion = {};
			return pose;
		};

		if (ctx.preparePlayback)
		{
			for (const auto& update : updates)
				if (const auto* state = findState(update.first)) sampleState(*state, update.second);
			return PlaybackPlaceholder();
		}
		std::unordered_map<std::string, AnimGraphPose> poses;
		auto poseFor = [&](const std::string& name) -> AnimGraphPose
		{
			auto cached = poses.find(name);
			if (cached != poses.end()) return cached->second;
			const auto* state = findState(name);
			auto pose = state ? sampleState(*state, runtime.GetStateWeight(name)) : AnimGraphPose{};
			poses.emplace(name, pose);
			return pose;
		};
		if (runtime.activeTransitions.empty()) return poseFor(runtime.currentStateName);
		AnimGraphPose accumulated;
		// Once a later transition has reached full weight, every earlier pose in
		// the stack is mathematically discarded.  Staged playback also stops
		// updating those zero-weight paths, so do not sample them for the blend.
		size_t firstRelevant = 0;
		for (size_t i = 0; i < runtime.activeTransitions.size(); ++i)
			if (runtime.activeTransitions[i].alpha >= .99999f) firstRelevant = i;
		if (runtime.activeTransitions[firstRelevant].alpha >= .99999f)
		{
			accumulated = poseFor(runtime.activeTransitions[firstRelevant].nextStateName);
			++firstRelevant;
		}
		for (size_t i = firstRelevant; i < runtime.activeTransitions.size(); ++i)
		{
			const auto& active = runtime.activeTransitions[i];
			if (!accumulated.valid) accumulated = poseFor(active.previousStateName);
			const float alpha = active.alpha;
			if (alpha <= .00001f) continue;
			const auto incomingPose = poseFor(active.nextStateName);
			if (alpha >= .99999f) { accumulated = incomingPose; continue; }
			// UE在整个过渡栈完成后才归一化旋转；中间四元数保持加权累积结果。
			auto blended = active.linearRotationBlend
				? VansAnimationLayerMixer::BlendWeighted({ accumulated, incomingPose }, { 1.0f - alpha, alpha })
				: VansAnimationLayerMixer::BlendOverride(accumulated, incomingPose, alpha);
			if (!blended.valid || !ctx.skeleton) return blended;
			for (size_t bone = 0; active.linearRotationBlend && bone < blended.localPose.size(); ++bone)
			{
				const auto& a = accumulated.localPose[bone].rotation; const auto& b = incomingPose.localPose[bone].rotation;
				blended.localPose[bone].rotation = a * (1 - alpha) + b * (glm::dot(a, b) < 0 ? -alpha : alpha);
			}
			for (const auto& factor : active.boneBlendFactors)
			{
				auto bone = ctx.skeleton->boneNameToIndex.find(factor.first);
				if (bone == ctx.skeleton->boneNameToIndex.end() || bone->second < 0
					|| static_cast<size_t>(bone->second) >= blended.localPose.size()) continue;
				const float incoming = std::max(alpha * factor.second, .00001f);
				const float outgoing = std::max((1.0f - alpha) / factor.second, .00001f);
				const float weight = incoming / (incoming + outgoing);
				const auto& a = accumulated.localPose[bone->second]; const auto& b = incomingPose.localPose[bone->second];
				auto& target = blended.localPose[bone->second];
				target.translation = glm::mix(a.translation, b.translation, weight);
				target.scale = glm::mix(a.scale, b.scale, weight);
				target.rotation = active.linearRotationBlend
					? a.rotation * (1.0f - weight) + b.rotation * (glm::dot(a.rotation, b.rotation) < 0.0f ? -weight : weight)
					: glm::normalize(glm::slerp(a.rotation, b.rotation, weight));
			}
			accumulated = std::move(blended);
		}
		for (auto& bone : accumulated.localPose) bone.rotation = glm::normalize(bone.rotation);
		return accumulated;
	}

	// ═════════════════════════════════════════════════════════════
	//  VansAnimGraph
	// ═════════════════════════════════════════════════════════════

	VansAnimGraph::VansAnimGraph()  = default;
	VansAnimGraph::~VansAnimGraph() = default;

	namespace
	{
		template<typename Node>
		std::unique_ptr<VansAnimGraphNode> CloneNodeAs(const VansAnimGraphNode& source)
		{
			return std::make_unique<Node>(static_cast<const Node&>(source));
		}

		std::unique_ptr<VansAnimGraphNode> CloneNodeDefinition(const VansAnimGraphNode& source)
		{
			switch (source.GetType())
			{
			case VansAnimGraphNodeType::Entry: return CloneNodeAs<AnimGraphEntryNode>(source);
			case VansAnimGraphNodeType::Output: return CloneNodeAs<AnimGraphOutputNode>(source);
			case VansAnimGraphNodeType::Clip: return CloneNodeAs<AnimGraphClipNode>(source);
			case VansAnimGraphNodeType::Blend: return CloneNodeAs<AnimGraphBlendNode>(source);
			case VansAnimGraphNodeType::Blend1D: return CloneNodeAs<AnimGraphBlend1DNode>(source);
			case VansAnimGraphNodeType::BlendSpace2D: return CloneNodeAs<AnimGraphBlendSpace2DNode>(source);
			case VansAnimGraphNodeType::MultiWayBlend: return CloneNodeAs<AnimGraphMultiWayBlendNode>(source);
			case VansAnimGraphNodeType::ModifyCurve: return CloneNodeAs<AnimGraphModifyCurveNode>(source);
			case VansAnimGraphNodeType::ComponentBoneScale: return CloneNodeAs<AnimGraphComponentBoneScaleNode>(source);
			case VansAnimGraphNodeType::ComponentBoneTransform: return CloneNodeAs<AnimGraphComponentBoneTransformNode>(source);
			case VansAnimGraphNodeType::IfCondition: return CloneNodeAs<AnimGraphIfConditionNode>(source);
			case VansAnimGraphNodeType::Switch: return CloneNodeAs<AnimGraphSwitchNode>(source);
			case VansAnimGraphNodeType::BlendListByEnum: return CloneNodeAs<AnimGraphBlendListByEnumNode>(source);
			case VansAnimGraphNodeType::AdditiveBlend: return CloneNodeAs<AnimGraphAdditiveBlendNode>(source);
			case VansAnimGraphNodeType::Inertialization: return CloneNodeAs<AnimGraphInertializationNode>(source);
			case VansAnimGraphNodeType::SpeedScale: return CloneNodeAs<AnimGraphSpeedScaleNode>(source);
			case VansAnimGraphNodeType::StateMachine: return CloneNodeAs<AnimGraphStateMachineNode>(source);
			case VansAnimGraphNodeType::MotionMatching: return CloneNodeAs<AnimGraphMotionMatchingNode>(source);
			case VansAnimGraphNodeType::Slot: return CloneNodeAs<AnimGraphSlotNode>(source);
			case VansAnimGraphNodeType::TargetPoseInput: return CloneNodeAs<AnimGraphTargetPoseInputNode>(source);
			case VansAnimGraphNodeType::Goal: return CloneNodeAs<AnimGraphGoalNode>(source);
			case VansAnimGraphNodeType::AimConstraint: return CloneNodeAs<AnimGraphAimConstraintNode>(source);
			case VansAnimGraphNodeType::Grounding: return CloneNodeAs<AnimGraphGroundingNode>(source);
			case VansAnimGraphNodeType::LimbIK: return CloneNodeAs<AnimGraphLimbIKNode>(source);
			case VansAnimGraphNodeType::ChainIK: return CloneNodeAs<AnimGraphChainIKNode>(source);
			case VansAnimGraphNodeType::PoseCheckpoint: return CloneNodeAs<AnimGraphPoseCheckpointNode>(source);
			case VansAnimGraphNodeType::RotationDistribution: return CloneNodeAs<AnimGraphRotationDistributionNode>(source);
			case VansAnimGraphNodeType::SplineIK: return CloneNodeAs<AnimGraphSplineIKNode>(source);
			case VansAnimGraphNodeType::SaveCachedPose: return CloneNodeAs<AnimGraphSaveCachedPoseNode>(source);
			case VansAnimGraphNodeType::UseCachedPose: return CloneNodeAs<AnimGraphUseCachedPoseNode>(source);
			case VansAnimGraphNodeType::PoseSnapshot: return CloneNodeAs<AnimGraphPoseSnapshotNode>(source);
			case VansAnimGraphNodeType::PoseHistoryBlend: return CloneNodeAs<AnimGraphPoseHistoryBlendNode>(source);
			case VansAnimGraphNodeType::LayeredBlendPerBone: return CloneNodeAs<AnimGraphLayeredBlendPerBoneNode>(source);
			}
			return nullptr;
		}
	}

	std::unique_ptr<VansAnimGraph> VansAnimGraph::Clone() const
	{
		auto clone = std::make_unique<VansAnimGraph>();
		clone->m_Nodes.reserve(m_Nodes.size());
		for (const auto& [nodeId, node] : m_Nodes)
		{
			if (!node)
				return nullptr;
			auto clonedNode = CloneNodeDefinition(*node);
			if (!clonedNode)
				return nullptr;
			clone->m_Nodes.emplace(nodeId, std::move(clonedNode));
		}
		clone->m_Links = m_Links;
		clone->m_EntryNodeId = m_EntryNodeId;
		clone->m_OutputNodeId = m_OutputNodeId;
		clone->m_NextNodeId = m_NextNodeId;
		clone->m_NextLinkId = m_NextLinkId;
		return clone;
	}

	int VansAnimGraph::AddNode(std::unique_ptr<VansAnimGraphNode> node)
	{
		if (!node)
			return -1;
		if (node->GetType() == VansAnimGraphNodeType::Entry && m_EntryNodeId >= 0)
			return -1;
		if (node->GetType() == VansAnimGraphNodeType::Output && m_OutputNodeId >= 0)
			return -1;

		int id = m_NextNodeId++;
		node->m_NodeId = id;

		// 自动记录 Entry / Output 节点
		if (node->GetType() == VansAnimGraphNodeType::Entry)
			m_EntryNodeId = id;
		else if (node->GetType() == VansAnimGraphNodeType::Output)
			m_OutputNodeId = id;

		m_Nodes[id] = std::move(node);
		return id;
	}

	bool VansAnimGraph::AddNodeWithId(std::unique_ptr<VansAnimGraphNode> node, int nodeId)
	{
		if (!node || nodeId <= 0 || m_Nodes.find(nodeId) != m_Nodes.end())
			return false;
		if (node->GetType() == VansAnimGraphNodeType::Entry && m_EntryNodeId >= 0)
			return false;
		if (node->GetType() == VansAnimGraphNodeType::Output && m_OutputNodeId >= 0)
			return false;

		node->m_NodeId = nodeId;
		if (node->GetType() == VansAnimGraphNodeType::Entry)
			m_EntryNodeId = nodeId;
		else if (node->GetType() == VansAnimGraphNodeType::Output)
			m_OutputNodeId = nodeId;
		m_Nodes.emplace(nodeId, std::move(node));
		m_NextNodeId = std::max(m_NextNodeId, nodeId + 1);
		return true;
	}

	void VansAnimGraph::RemoveNode(int nodeId)
	{
		// 删除相关连线
		m_Links.erase(
			std::remove_if(m_Links.begin(), m_Links.end(),
				[nodeId](const AnimGraphLink& l) {
					return l.fromNodeId == nodeId || l.toNodeId == nodeId;
				}),
			m_Links.end());

		if (nodeId == m_EntryNodeId)  m_EntryNodeId = -1;
		if (nodeId == m_OutputNodeId) m_OutputNodeId = -1;

		m_Nodes.erase(nodeId);
	}

	VansAnimGraphNode* VansAnimGraph::GetNode(int nodeId)
	{
		auto it = m_Nodes.find(nodeId);
		return (it != m_Nodes.end()) ? it->second.get() : nullptr;
	}

	const VansAnimGraphNode* VansAnimGraph::GetNode(int nodeId) const
	{
		auto it = m_Nodes.find(nodeId);
		return (it != m_Nodes.end()) ? it->second.get() : nullptr;
	}

	int VansAnimGraph::AddLink(int fromNodeId, int fromPinIndex, int toNodeId, int toPinIndex)
	{
		VansAnimGraphNode* fromNode = GetNode(fromNodeId);
		VansAnimGraphNode* toNode = GetNode(toNodeId);
		if (!fromNode || !toNode || fromNodeId == toNodeId)
			return -1;

		const std::vector<AnimGraphPin> fromPins = fromNode->GetPins();
		const std::vector<AnimGraphPin> toPins = toNode->GetPins();
		const AnimGraphPin* outputPin = nullptr;
		const AnimGraphPin* inputPin = nullptr;
		for (const AnimGraphPin& pin : fromPins)
		{
			if (pin.kind == AnimGraphPinKind::Output && pin.pinIndex == fromPinIndex)
			{
				outputPin = &pin;
				break;
			}
		}
		for (const AnimGraphPin& pin : toPins)
		{
			if (pin.kind == AnimGraphPinKind::Input && pin.pinIndex == toPinIndex)
			{
				inputPin = &pin;
				break;
			}
		}
		if (!outputPin || !inputPin || outputPin->type != inputPin->type)
			return -1;

		// 检查目标输入 Pin 是否已有连线（一个输入只能有一条连线）
		for (const auto& link : m_Links)
		{
			if (link.toNodeId == toNodeId && link.toPinIndex == toPinIndex)
				return -1;  // 已有连线，拒绝
		}

		// 新边 from -> to；若已有 to -> ... -> from 路径则会形成环。
		std::vector<int> pending{ toNodeId };
		std::unordered_set<int> visited;
		while (!pending.empty())
		{
			const int current = pending.back();
			pending.pop_back();
			if (current == fromNodeId)
				return -1;
			if (!visited.insert(current).second)
				continue;
			for (const AnimGraphLink& existing : m_Links)
			{
				if (existing.fromNodeId == current)
					pending.push_back(existing.toNodeId);
			}
		}

		AnimGraphLink link;
		link.linkId       = m_NextLinkId++;
		link.fromNodeId   = fromNodeId;
		link.fromPinIndex = fromPinIndex;
		link.toNodeId     = toNodeId;
		link.toPinIndex   = toPinIndex;
		m_Links.push_back(link);
		return link.linkId;
	}

	bool VansAnimGraph::AddLinkWithId(int linkId, int fromNodeId, int fromPinIndex,
	                                  int toNodeId, int toPinIndex)
	{
		if (linkId <= 0 || std::any_of(m_Links.begin(), m_Links.end(),
			[linkId](const AnimGraphLink& link) { return link.linkId == linkId; }))
			return false;
		const int generatedId = AddLink(fromNodeId, fromPinIndex, toNodeId, toPinIndex);
		if (generatedId < 0)
			return false;
		m_Links.back().linkId = linkId;
		m_NextLinkId = std::max(m_NextLinkId, linkId + 1);
		return true;
	}

	void VansAnimGraph::RemoveLink(int linkId)
	{
		m_Links.erase(
			std::remove_if(m_Links.begin(), m_Links.end(),
				[linkId](const AnimGraphLink& l) { return l.linkId == linkId; }),
			m_Links.end());
	}

	const VansAnimGraphNode* VansAnimGraph::GetInputNode(int nodeId, int inputPinIndex) const
	{
		for (const auto& link : m_Links)
		{
			if (link.toNodeId == nodeId && link.toPinIndex == inputPinIndex)
			{
				auto it = m_Nodes.find(link.fromNodeId);
				if (it != m_Nodes.end())
					return it->second.get();
			}
		}
		return nullptr;
	}

	bool VansAnimGraph::BuildExecutionPlan(std::vector<int>& outPlan, std::string& outError) const
	{
		outPlan.clear();
		outError.clear();
		if (m_OutputNodeId < 0 || !GetNode(m_OutputNodeId))
		{
			outError = "Animation graph requires exactly one Output node";
			return false;
		}

		std::unordered_map<int, int> visitState;
		const bool stagedGraph = std::any_of(m_Nodes.begin(), m_Nodes.end(), [](const auto& pair)
		{
			return RequiresStagedPlayback(*pair.second);
		});
		auto cacheWriter = [&](const VansAnimGraphNode* node) -> int
		{
			if (node->GetType() != VansAnimGraphNodeType::UseCachedPose) return -1;
			const auto& name = static_cast<const AnimGraphUseCachedPoseNode*>(node)->m_CacheName;
			for (const auto& [id, candidate] : m_Nodes)
				if (candidate->GetType() == VansAnimGraphNodeType::SaveCachedPose
					&& static_cast<const AnimGraphSaveCachedPoseNode*>(candidate.get())->m_CacheName == name) return id;
			return -1;
		};
		std::function<bool(int)> visit = [&](int nodeId)
		{
			int& visitMark = visitState[nodeId];
			if (visitMark == 2)
				return true;
			if (visitMark == 1)
			{
				outError = "Animation graph contains a directed cycle at node " + std::to_string(nodeId);
				return false;
			}
			const VansAnimGraphNode* node = GetNode(nodeId);
			if (!node)
			{
				outError = "Animation graph execution plan references missing node " + std::to_string(nodeId);
				return false;
			}

			visitMark = 1;
			if(node->GetType()==VansAnimGraphNodeType::BlendSpace2D
				&& !static_cast<const AnimGraphBlendSpace2DNode*>(node)->ValidateSampleGrid(outError))return false;
			if (const int writer = cacheWriter(node); writer >= 0 && !visit(writer)) return false;
			std::vector<const AnimGraphLink*> inputs;
			for (const AnimGraphLink& link : m_Links)
				if (link.toNodeId == nodeId)
					inputs.push_back(&link);
			std::sort(inputs.begin(), inputs.end(), [](const AnimGraphLink* first, const AnimGraphLink* second)
			{
				if (first->toPinIndex != second->toPinIndex)
					return first->toPinIndex < second->toPinIndex;
				return first->fromNodeId < second->fromNodeId;
			});
			for (const AnimGraphLink* link : inputs)
				if (!visit(link->fromNodeId))
					return false;
			// A state may reference a complete pose subgraph (for example a
			// BlendSpace or layered pose) instead of a single clip.  These
			// references are part of the graph's dependency tree even though they
			// are not represented as ordinary input links on the StateMachine
			// node.  Visit them before publishing the StateMachine so the plan is
			// topologically ordered and so unreferenced pose nodes are rejected.
			if (node->GetType() == VansAnimGraphNodeType::StateMachine)
			{
				const auto* stateMachine = static_cast<const AnimGraphStateMachineNode*>(node);
				if (stateMachine->m_MaxTransitionsPerFrame < 1)
				{ outError = "State machine requires a positive transition limit"; return false; }
				for (const AnimatorState& animatorState : stateMachine->m_States)
				{
					if (animatorState.poseNodeId >= 0 && !visit(animatorState.poseNodeId))
						return false;
				}
			}
			visitMark = 2;
			outPlan.push_back(nodeId);
			return true;
		};

		if (!visit(m_OutputNodeId))
			return false;
		for (const auto& [nodeId, node] : m_Nodes)
		{
			if (node && node->GetType() != VansAnimGraphNodeType::Entry
			    && visitState[nodeId] != 2)
			{
				outError = "Animation graph contains unreachable node " + std::to_string(nodeId);
				outPlan.clear();
				return false;
			}
		}

		// 每条路径都必须有接收器，不能把惯性化静默降级成普通交叉混合。
		std::set<std::pair<int, bool>> inertialPaths;
		auto validateInertia = [&](auto&& self, int id, bool hasReceiver) -> bool
		{
			if (!inertialPaths.emplace(id, hasReceiver).second) return true;
			const auto* node = GetNode(id);
			if (node->GetType() == VansAnimGraphNodeType::Inertialization)
			{
				const float distance = static_cast<const AnimGraphInertializationNode*>(node)->m_TeleportDistance;
				if (!std::isfinite(distance) || distance < 0) { outError = "Invalid inertialization teleport distance"; return false; }
				hasReceiver = true;
			}
			if (node->GetType() == VansAnimGraphNodeType::StateMachine)
			{
				const auto* machine = static_cast<const AnimGraphStateMachineNode*>(node);
				for (const auto& transition : machine->m_Transitions)
					if (transition.inertialization && (!hasReceiver || !transition.boneBlendFactors.empty()))
					{ outError = "Inertial transition requires a downstream Inertialization node and no unsupported bone duration profile"; return false; }
				for (const auto& state : machine->m_States)
					if (state.poseNodeId >= 0 && !self(self, state.poseNodeId, hasReceiver)) return false;
			}
			if (const int writer = cacheWriter(node); writer >= 0 && !self(self, writer, hasReceiver)) return false;
			for (const auto& link : m_Links)
				if (link.toNodeId == id && !self(self, link.fromNodeId, hasReceiver)) return false;
			return true;
		};
		if (!validateInertia(validateInertia, m_OutputNodeId, false)) return false;

		// 同步空间独占其样本时钟，禁止一个 Clip 同时成为普通播放器或其他空间的样本。
		for (const auto& [id, node] : m_Nodes)
		{
			if (node->GetType() == VansAnimGraphNodeType::LayeredBlendPerBone)
			{
				const auto& layer = *static_cast<const AnimGraphLayeredBlendPerBoneNode*>(node.get());
				if (layer.m_MeshSpaceRotationOnly && (layer.m_RotationSpace != VansRotationBlendSpace::Mesh
					|| layer.m_BlendMode != VansLayerBlendMode::Override || layer.m_ApplyAdditiveInput))
				{ outError = "Mesh rotation-only blend requires an override layer without additive input"; outPlan.clear(); return false; }
			}
			if (node->GetType() == VansAnimGraphNodeType::Blend)
			{
				const auto& blend = *static_cast<const AnimGraphBlendNode*>(node.get());
				if ((blend.m_MapAlpha && (!std::isfinite(blend.m_AlphaInMin) || !std::isfinite(blend.m_AlphaInMax)
					|| !std::isfinite(blend.m_AlphaOutMin) || !std::isfinite(blend.m_AlphaOutMax) || blend.m_AlphaInMin == blend.m_AlphaInMax))
					|| (blend.m_InterpolateAlpha && (!std::isfinite(blend.m_AlphaSpeedIncreasing) || !std::isfinite(blend.m_AlphaSpeedDecreasing)
						|| blend.m_AlphaSpeedIncreasing < 0 || blend.m_AlphaSpeedDecreasing < 0)))
				{ outError = "Blend alpha mapping/interpolation values invalid"; outPlan.clear(); return false; }
			}
			if (node->GetType() == VansAnimGraphNodeType::Clip)
			{
				const auto* clip = static_cast<const AnimGraphClipNode*>(node.get());
				if (!std::isfinite(clip->m_SampleTime) || (clip->m_SampleTime < 0 && clip->m_SampleTime != -1))
				{ outError = "Explicit sample time must be nonnegative or disabled (-1)"; outPlan.clear(); return false; }
				if (clip->m_SampleTimeOutputs && !clip->HasExplicitSampleTime())
				{ outError = "External-time outputs require an explicit sample clock"; outPlan.clear(); return false; }
				if(clip->m_SampleFromZeroOnEpoch && (!clip->m_SampleTimeOutputs || clip->m_SampleEpochParameter.empty()))
				{outError="Traversal from zero requires an external output clock and epoch parameter";outPlan.clear();return false;}
				if (!clip->m_LoopParameter.empty() && clip->HasExplicitSampleTime() && !clip->m_SampleTimeOutputs)
				{ outError = "Explicit sample Clip cannot bind a loop parameter"; outPlan.clear(); return false; }
				if (clip->m_SyncGroup.empty()) continue;
				if (clip->HasExplicitSampleTime() || !std::isfinite(clip->m_Speed) || clip->m_Speed < 0)
				{ outError = "Sync group Clip must have nonnegative speed and no explicit sample time"; outPlan.clear(); return false; }
			}
			else if (node->GetType() == VansAnimGraphNodeType::BlendSpace2D)
			{
				const auto* blend = static_cast<const AnimGraphBlendSpace2DNode*>(node.get());
				if (blend->m_SyncGroup.empty()) continue;
				if (!blend->m_SynchronizeSamples)
				{ outError = "Sync group BlendSpace must own its sample clocks"; outPlan.clear(); return false; }
			}
		}
		if (stagedGraph)
			for (const auto& [id, node] : m_Nodes)
				if (node->GetType() == VansAnimGraphNodeType::MotionMatching)
				{ outError = "MotionMatching cannot participate in a staged sync-group graph"; outPlan.clear(); return false; }
		for (const auto& [nodeId, node] : m_Nodes)
		{
			if (!node || node->GetType() != VansAnimGraphNodeType::BlendSpace2D) continue;
			const auto* blend = static_cast<const AnimGraphBlendSpace2DNode*>(node.get());
			if (!std::isfinite(blend->m_StartPosition) || blend->m_StartPosition < 0 || blend->m_StartPosition > 1
				|| (blend->m_SynchronizeSamples && (!blend->m_SampleGrid.IsEnabled() && (!blend->m_BilinearGrid || blend->m_Samples.size() != 4))))
			{ outError = "BlendSpace start position or synchronized grid is invalid"; outPlan.clear(); return false; }
			if (!blend->m_SynchronizeSamples) continue;
			for (int i = 0; i < static_cast<int>(blend->m_Samples.size()); ++i)
			{
				const auto* input = GetInputNode(nodeId, i);
				if (!input || input->GetType() != VansAnimGraphNodeType::Clip)
				{ outError = "Synchronized BlendSpace requires direct Clip inputs"; outPlan.clear(); return false; }
				const auto* clip = static_cast<const AnimGraphClipNode*>(input);
				bool exclusive = std::count_if(m_Links.begin(), m_Links.end(), [&](const auto& link)
					{ return link.fromNodeId == input->GetNodeId(); }) == 1;
				for (const auto& [otherId, other] : m_Nodes)
					if (other && other->GetType() == VansAnimGraphNodeType::StateMachine)
						for (const auto& state : static_cast<const AnimGraphStateMachineNode*>(other.get())->m_States)
							exclusive = exclusive && state.poseNodeId != input->GetNodeId();
				if (!exclusive || !clip->m_Loop || !clip->m_LoopParameter.empty() || clip->HasExplicitSampleTime() || !clip->m_SyncGroup.empty()
					|| !std::isfinite(clip->m_Speed) || clip->m_Speed < 0)
				{ outError = "Synchronized BlendSpace requires exclusive looping Clips with nonnegative speed"; outPlan.clear(); return false; }
			}
		}

		// A stateful source may be shared, but every path to it must cross the same
		// SpeedScale nodes. Otherwise a single playback clock would have two speeds.
		std::unordered_map<int, std::vector<int>> sourceSpeedPaths;
		std::set<std::pair<int,std::vector<int>>> validatedSpeedPaths;
		std::function<bool(int, std::vector<int>)> validateSpeedPath =
			[&](int nodeId, std::vector<int> speedPath)
		{
			const VansAnimGraphNode* node = GetNode(nodeId);
			if (!node)
				return false;
			if (node->GetType() == VansAnimGraphNodeType::SpeedScale)
				speedPath.push_back(nodeId);
			// 同一 DAG 节点与同一速率路径只需检查一次，仍保留不同路径的冲突检查。
			if(!validatedSpeedPaths.emplace(nodeId,speedPath).second)return true;
			const bool statefulSource = node->GetType() == VansAnimGraphNodeType::Clip
				|| node->GetType() == VansAnimGraphNodeType::StateMachine
				|| node->GetType() == VansAnimGraphNodeType::MotionMatching;
			if (statefulSource)
			{
				auto [found, inserted] = sourceSpeedPaths.emplace(nodeId, speedPath);
				if (!inserted && found->second != speedPath)
				{
					outError = "Animation graph routes stateful node " + std::to_string(nodeId)
						+ " through conflicting SpeedScale paths";
					return false;
				}
			}
			for (const AnimGraphLink& link : m_Links)
				if (link.toNodeId == nodeId && !validateSpeedPath(link.fromNodeId, speedPath))
					return false;
			if (const int writer = cacheWriter(node); writer >= 0 && !validateSpeedPath(writer, speedPath)) return false;
			if (node->GetType() == VansAnimGraphNodeType::StateMachine)
			{
				const auto* stateMachine = static_cast<const AnimGraphStateMachineNode*>(node);
				for (const AnimatorState& state : stateMachine->m_States)
					if (state.poseNodeId >= 0
						&& !validateSpeedPath(state.poseNodeId, speedPath))
						return false;
			}
			return true;
		};
		if (!validateSpeedPath(m_OutputNodeId, {}))
		{
			outPlan.clear();
			return false;
		}
		return true;
	}

	bool VansAnimGraph::ValidateCharacterMotionGraph(std::string& error) const
	{
		std::vector<int> plan;
		if (!BuildExecutionPlan(plan,error)) return false;
		for (const auto& [id,node] : GetNodes())
		{
			const auto type=node->GetType();
			if (type==VansAnimGraphNodeType::Clip)
			{
				const auto* clip=static_cast<const AnimGraphClipNode*>(node.get());
				if ((clip->m_SampleTimeParameter.empty() && clip->m_SampleTime<0) || !clip->m_SampleTimeOutputs)
				{ error="Character Motion Graph Clips require explicit sample time and sampleTimeOutputs"; return false; }
			}
			else if (type!=VansAnimGraphNodeType::Blend && type!=VansAnimGraphNodeType::Switch && type!=VansAnimGraphNodeType::Output)
			{ error="Character Motion Graph supports only externally timed Clip, Blend, Switch and Output nodes"; return false; }
		}
		return true;
	}

	// ─── 节点工厂 ──────────────────────────────────────────────

	std::unique_ptr<VansAnimGraphNode> VansAnimGraph::CreateNodeByType(VansAnimGraphNodeType type)
	{
		switch (type)
		{
		case VansAnimGraphNodeType::Entry:         return std::make_unique<AnimGraphEntryNode>();
		case VansAnimGraphNodeType::Output:        return std::make_unique<AnimGraphOutputNode>();
		case VansAnimGraphNodeType::Clip:          return std::make_unique<AnimGraphClipNode>();
		case VansAnimGraphNodeType::Blend:         return std::make_unique<AnimGraphBlendNode>();
		case VansAnimGraphNodeType::Blend1D:       return std::make_unique<AnimGraphBlend1DNode>();
		case VansAnimGraphNodeType::BlendSpace2D:  return std::make_unique<AnimGraphBlendSpace2DNode>();
		case VansAnimGraphNodeType::MultiWayBlend: return std::make_unique<AnimGraphMultiWayBlendNode>();
		case VansAnimGraphNodeType::ModifyCurve: return std::make_unique<AnimGraphModifyCurveNode>();
		case VansAnimGraphNodeType::ComponentBoneScale: return std::make_unique<AnimGraphComponentBoneScaleNode>();
		case VansAnimGraphNodeType::ComponentBoneTransform: return std::make_unique<AnimGraphComponentBoneTransformNode>();
		case VansAnimGraphNodeType::IfCondition:   return std::make_unique<AnimGraphIfConditionNode>();
		case VansAnimGraphNodeType::Switch:        return std::make_unique<AnimGraphSwitchNode>();
		case VansAnimGraphNodeType::BlendListByEnum: return std::make_unique<AnimGraphBlendListByEnumNode>();
		case VansAnimGraphNodeType::AdditiveBlend: return std::make_unique<AnimGraphAdditiveBlendNode>();
		case VansAnimGraphNodeType::Inertialization: return std::make_unique<AnimGraphInertializationNode>();
		case VansAnimGraphNodeType::SpeedScale:    return std::make_unique<AnimGraphSpeedScaleNode>();
		case VansAnimGraphNodeType::StateMachine:  return std::make_unique<AnimGraphStateMachineNode>();
		case VansAnimGraphNodeType::MotionMatching:return std::make_unique<AnimGraphMotionMatchingNode>();
		case VansAnimGraphNodeType::Slot:          return std::make_unique<AnimGraphSlotNode>();
		case VansAnimGraphNodeType::TargetPoseInput:return std::make_unique<AnimGraphTargetPoseInputNode>();
		case VansAnimGraphNodeType::Goal:          return std::make_unique<AnimGraphGoalNode>();
		case VansAnimGraphNodeType::AimConstraint: return std::make_unique<AnimGraphAimConstraintNode>();
		case VansAnimGraphNodeType::Grounding:     return std::make_unique<AnimGraphGroundingNode>();
		case VansAnimGraphNodeType::LimbIK:        return std::make_unique<AnimGraphLimbIKNode>();
		case VansAnimGraphNodeType::ChainIK:       return std::make_unique<AnimGraphChainIKNode>();
		case VansAnimGraphNodeType::RotationDistribution: return std::make_unique<AnimGraphRotationDistributionNode>();
		case VansAnimGraphNodeType::SplineIK: return std::make_unique<AnimGraphSplineIKNode>();
		case VansAnimGraphNodeType::PoseCheckpoint: return std::make_unique<AnimGraphPoseCheckpointNode>();
		case VansAnimGraphNodeType::SaveCachedPose: return std::make_unique<AnimGraphSaveCachedPoseNode>();
		case VansAnimGraphNodeType::UseCachedPose: return std::make_unique<AnimGraphUseCachedPoseNode>();
		case VansAnimGraphNodeType::PoseSnapshot: return std::make_unique<AnimGraphPoseSnapshotNode>();
		case VansAnimGraphNodeType::PoseHistoryBlend: return std::make_unique<AnimGraphPoseHistoryBlendNode>();
		case VansAnimGraphNodeType::LayeredBlendPerBone: return std::make_unique<AnimGraphLayeredBlendPerBoneNode>();
		}
		return nullptr;
	}

	std::unique_ptr<VansAnimGraphNode> VansAnimGraph::CreateNodeByTypeName(const std::string& typeName)
	{
		for (const auto& [type, name] : VansAnimGraphNodeTypeNames)
			if (typeName == name) return CreateNodeByType(type);
		return nullptr;
	}

	// ═════════════════════════════════════════════════════════════
	//  IK Node 实现
	// ═════════════════════════════════════════════════════════════

	// 从 ctx.parameters 读取 Vector3 参数
	AnimGraphMotionMatchingNode::AnimGraphMotionMatchingNode()
	{
		m_Type = VansAnimGraphNodeType::MotionMatching;
		m_Name = "MotionMatching";
	}

	std::vector<AnimGraphPin> AnimGraphMotionMatchingNode::GetPins() const
	{
		return {
			{ 0, "FallbackPose", AnimGraphPinType::Pose, AnimGraphPinKind::Input  },
			{ 0, "OutPose",      AnimGraphPinType::Pose, AnimGraphPinKind::Output }
		};
	}

	AnimGraphPose AnimGraphMotionMatchingNode::Evaluate(const AnimGraphContext& ctx,
	                                                   VansAnimGraphInstance& instance) const
	{
		if (ctx.motionMatching && ctx.skeleton && ctx.clips && ctx.parameters)
		{
			AnimGraphPose pose;
			if (ctx.motionMatching->Evaluate(ctx.deltaTime,
			                               *ctx.skeleton,
			                               *ctx.clips,
			                               *ctx.parameters,
			                               ctx.characterTrajectory,
			                               pose))
			{
				pose.valid = pose.localPose.size() == ctx.skeleton->bones.size();
				if (pose.valid)
					return pose;
			}
		}

		if (!m_EnableFallbackInput)
			return {};

		return EvaluateInputPose(instance, m_NodeId, 0, ctx);
	}

	AnimGraphSlotNode::AnimGraphSlotNode()
	{
		m_Type = VansAnimGraphNodeType::Slot;
		m_Name = "Slot";
	}

	AnimGraphSaveCachedPoseNode::AnimGraphSaveCachedPoseNode()
	{
		m_Type = VansAnimGraphNodeType::SaveCachedPose;
		m_Name = "Save Cached Pose";
	}

	std::vector<AnimGraphPin> AnimGraphSaveCachedPoseNode::GetPins() const
	{
		return {
			{ 0, "InputPose", AnimGraphPinType::Pose, AnimGraphPinKind::Input },
			{ 0, "OutPose", AnimGraphPinType::Pose, AnimGraphPinKind::Output }
		};
	}

	AnimGraphPose AnimGraphSaveCachedPoseNode::Evaluate(
		const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{
		AnimGraphPose pose = EvaluateInputPose(instance, GetNodeId(), 0, ctx);
		if (!m_CacheName.empty())
			StoreCachedPose(instance, m_CacheName, pose);
		return pose;
	}

	AnimGraphUseCachedPoseNode::AnimGraphUseCachedPoseNode()
	{
		m_Type = VansAnimGraphNodeType::UseCachedPose;
		m_Name = "Use Cached Pose";
	}

	std::vector<AnimGraphPin> AnimGraphUseCachedPoseNode::GetPins() const
	{
		return { { 0, "OutPose", AnimGraphPinType::Pose, AnimGraphPinKind::Output } };
	}

	AnimGraphPose AnimGraphUseCachedPoseNode::Evaluate(
		const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{
		if (ctx.stagedPlayback)
			for (const auto& [id, node] : instance.GetDefinition().GetNodes())
				if (node->GetType() == VansAnimGraphNodeType::SaveCachedPose
					&& static_cast<const AnimGraphSaveCachedPoseNode*>(node.get())->m_CacheName == m_CacheName)
					return EvaluateNodePose(instance, id, ctx, m_NodeId);
		const AnimGraphPose* pose = ResolveCachedPose(instance, m_CacheName);
		return pose ? *pose : AnimGraphPose{};
	}

	AnimGraphPoseSnapshotNode::AnimGraphPoseSnapshotNode()
	{
		m_Type = VansAnimGraphNodeType::PoseSnapshot;
		m_Name = "Pose Snapshot";
	}

	std::vector<AnimGraphPin> AnimGraphPoseSnapshotNode::GetPins() const
	{
		return { { 0, "OutPose", AnimGraphPinType::Pose, AnimGraphPinKind::Output } };
	}

	AnimGraphPose AnimGraphPoseSnapshotNode::Evaluate(
		const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{
		if (!ctx.skeleton) return {};
		const auto* saved = instance.FindPoseSnapshot(m_SnapshotName);
		AnimGraphPose result;
		// UE's PoseSnapshot starts from the reference pose when the named
		// snapshot has not been captured yet.
		if (!saved || saved->size() != ctx.skeleton->bones.size())
			VansAnimationLayerMixer::BuildBindPose(*ctx.skeleton, result.localPose);
		else
			result.localPose.assign(saved->begin(), saved->end());
		result.valid = true;
		return result;
	}

	AnimGraphPoseHistoryBlendNode::AnimGraphPoseHistoryBlendNode()
	{m_Type=VansAnimGraphNodeType::PoseHistoryBlend;m_Name="Pose History Blend";}

	std::vector<AnimGraphPin> AnimGraphPoseHistoryBlendNode::GetPins() const
	{
		std::vector<AnimGraphPin> pins{{0,"InputPose",AnimGraphPinType::Pose,AnimGraphPinKind::Input},{0,"OutPose",AnimGraphPinType::Pose,AnimGraphPinKind::Output}};
		if(!m_OutputWeightParameter.empty())pins.push_back({1,"LiveBasePose",AnimGraphPinType::Pose,AnimGraphPinKind::Input});
		return pins;
	}

	AnimGraphPose AnimGraphPoseHistoryBlendNode::Evaluate(const AnimGraphContext& ctx,VansAnimGraphInstance& instance) const
	{
		auto pose=EvaluateInputPose(instance,GetNodeId(),0,ctx);
		AnimGraphPose liveBase;
		if(!m_OutputWeightParameter.empty())liveBase=EvaluateInputPose(instance,GetNodeId(),1,ctx);
		if(ctx.preparePlayback)return PlaybackPlaceholder();
		if(!pose.valid || !ctx.skeleton || !ctx.parameters || pose.localPose.size()!=ctx.skeleton->bones.size())return {};
		float outputWeight=1.f;
		if(!m_OutputWeightParameter.empty())
		{
			const auto value=ctx.parameters->find(m_OutputWeightParameter);
			if(!liveBase.valid || liveBase.localPose.size()!=pose.localPose.size() || value==ctx.parameters->end() || !std::isfinite(value->second.floatVal))return {};
			outputWeight=std::clamp(value->second.floatVal,0.f,1.f);
		}
		const auto intValue=[&](const std::string& name,int value){if(name.empty())return value;const auto it=ctx.parameters->find(name);return it==ctx.parameters->end()?value:it->second.intVal;};
		const auto revision=intValue(m_RevisionParameter,0),mode=intValue(m_ModeParameter,0),maskIndex=intValue(m_MaskIndexParameter,0);
		const auto alphaIt=ctx.parameters->find(m_AlphaParameter);if(alphaIt==ctx.parameters->end() || !std::isfinite(alphaIt->second.floatVal) || mode<0 || mode>2)return {};
		const float alpha=std::clamp(alphaIt->second.floatVal,0.f,1.f);
		auto& state=instance.m_PoseHistoryStates[GetNodeId()];const auto signature=ctx.skeleton->ComputeSignature();
		if(state.skeletonSignature!=signature)
		{
			state={};state.skeletonSignature=signature;
			if(m_Masks.empty()){VansBoneMaskAsset mask;mask.id="pose-history-full";mask.name="Full";mask.defaultWeight=1;state.masks.push_back(VansBoneMaskCompiler::Compile(mask,*ctx.skeleton));}
			else for(const auto& mask:m_Masks)state.masks.push_back(VansBoneMaskCompiler::Compile(mask,*ctx.skeleton));
			if(m_DampingSeconds>0)state.dampingMask=VansBoneMaskCompiler::Compile(m_DampingMask,*ctx.skeleton);
		}
		if(maskIndex<0 || maskIndex>=static_cast<int>(state.masks.size()) || !state.masks[maskIndex].valid
			|| (m_DampingSeconds>0 && !state.dampingMask.valid))return {};
		const auto activeIt=ctx.parameters->find(m_ActiveParameter);
		if(!m_ActiveParameter.empty() && (activeIt==ctx.parameters->end() || !activeIt->second.boolVal))
		{state.initialized=false;state.cached.clear();state.previous.clear();state.origin.clear();state.cachedCoverage.clear();state.previousCoverage.clear();state.targetWorldRotations.clear();state.damped.assign(pose.localPose.size(),{});return m_OutputWeightParameter.empty()?pose:liveBase;}
		if(!state.initialized || state.revision!=revision)
		{
			state.previous=state.cached;state.previousCoverage=state.cachedCoverage;state.previousWorld=state.cachedWorld;
			const auto capture=ctx.parameters->find(m_HistorySnapshotParameter);
			if(!m_HistorySnapshotName.empty() && (m_HistorySnapshotParameter.empty() || (capture!=ctx.parameters->end() && capture->second.boolVal)))
				if(const auto* saved=instance.FindPoseSnapshot(m_HistorySnapshotName);saved && saved->size()==pose.localPose.size())state.previous=*saved;
			state.origin.clear();state.targetWorldRotations.clear();state.revision=revision;state.initialized=true;
		}
		const auto& mask=state.masks[maskIndex];std::vector<glm::vec3> coverage(pose.localPose.size());
		for(std::size_t i=0;i<coverage.size();++i)
		{
			coverage[i]=mask.channelWeights[i]*(m_RetainCurrentMaskWeights?1.f:mask.weights[i]);
			if(m_UnionMaskCoverage && alpha<1 && state.previousCoverage.size()==coverage.size())coverage[i]=glm::max(coverage[i],state.previousCoverage[i]);
		}
		if(mode!=2 && alpha<1 && state.previous.size()==pose.localPose.size())
		{
			if(mode==1 && state.origin.empty())state.origin.assign(pose.localPose.begin(),pose.localPose.end());
			for(std::size_t i=0;i<pose.localPose.size();++i)
			{
				auto& atom=pose.localPose[i];const auto rate=coverage[i]*((1-alpha)*(m_RetainCurrentMaskWeights?mask.weights[i]:1.f));auto old=state.previous[i];
				if(mode==1)
				{
					atom.translation+=(old.translation-state.origin[i].translation)*rate.x;
					atom.rotation=glm::normalize(glm::slerp(glm::quat(1,0,0,0),glm::normalize(old.rotation*glm::inverse(state.origin[i].rotation)),rate.y)*atom.rotation);
					continue;
				}
				const int parent=ctx.skeleton->bones[i].parentIndex;
				const bool rootChild=m_AlignRootChildren && parent>=0 && ctx.skeleton->bones[parent].parentIndex<0;
				glm::quat worldRotation(1,0,0,0),parentRotation(1,0,0,0);
				if(rootChild)
				{
					const auto priorWorld=state.previousWorld*VansPoseMath::Compose(state.previous[parent])*VansPoseMath::Compose(old);
					const auto parentWorld=ctx.ownerWorldTransform*VansPoseMath::Compose(pose.localPose[parent]);
					VansBoneTransform oldWorld,parentAtom;if(!VansPoseMath::TryDecompose(priorWorld,oldWorld) || !VansPoseMath::TryDecompose(parentWorld,parentAtom)
						|| !VansPoseMath::TryDecompose(glm::inverse(parentWorld)*priorWorld,old))return {};
					parentRotation=parentAtom.rotation;auto target=glm::normalize(parentRotation*atom.rotation);
					const auto last=state.targetWorldRotations.find(static_cast<int>(i));const auto reference=last==state.targetWorldRotations.end()?oldWorld.rotation:last->second;
					if(glm::dot(target,reference)<0)target=-target;state.targetWorldRotations[static_cast<int>(i)]=target;
					worldRotation=glm::normalize(glm::mix(oldWorld.rotation,target,1-rate.y));
				}
				atom.translation=glm::mix(atom.translation,old.translation,rate.x);atom.scale=glm::mix(atom.scale,old.scale,rate.z);
				if(rootChild)atom.rotation=glm::normalize(glm::inverse(parentRotation)*worldRotation);
				else {if(glm::dot(atom.rotation,old.rotation)<0)old.rotation=-old.rotation;atom.rotation=glm::normalize(atom.rotation*(1-rate.y)+old.rotation*rate.y);}
			}
		}
		if(m_DampingSeconds>0)
		{
			if(state.damped.size()!=pose.localPose.size())state.damped.assign(pose.localPose.size(),{});
			const float dt=ctx.inputDeltaTime>=0?ctx.inputDeltaTime:ctx.deltaTime,keep=std::exp(-std::max(0.f,dt)/m_DampingSeconds);
			for(std::size_t i=0;i<pose.localPose.size();++i)
			{
				const auto rate=keep*state.dampingMask.weights[i]*state.dampingMask.channelWeights[i];auto old=state.damped[i];auto& atom=pose.localPose[i];
				atom.translation=glm::mix(atom.translation,old.translation,rate.x);atom.scale=glm::mix(atom.scale,old.scale,rate.z);
				if(glm::dot(atom.rotation,old.rotation)<0)old.rotation=-old.rotation;atom.rotation=glm::normalize(atom.rotation*(1-rate.y)+old.rotation*rate.y);
			}
			state.damped.assign(pose.localPose.begin(),pose.localPose.end());
		}
		// 缓存内层已经显示的姿势；外层权重只作用于输出，不能写回历史。
		state.cached.assign(pose.localPose.begin(),pose.localPose.end());state.cachedCoverage=coverage;state.cachedWorld=ctx.ownerWorldTransform;
		if(!m_OutputWeightParameter.empty())for(std::size_t i=0;i<pose.localPose.size();++i)
		{
			const auto rate=coverage[i]*(outputWeight*(m_RetainCurrentMaskWeights?mask.weights[i]:1.f));auto& atom=pose.localPose[i];auto base=liveBase.localPose[i];
			atom.translation=glm::mix(base.translation,atom.translation,rate.x);atom.scale=glm::mix(base.scale,atom.scale,rate.z);
			if(glm::dot(base.rotation,atom.rotation)<0)atom.rotation=-atom.rotation;atom.rotation=glm::normalize(base.rotation*(1-rate.y)+atom.rotation*rate.y);
		}
		return pose;
	}

	AnimGraphLayeredBlendPerBoneNode::AnimGraphLayeredBlendPerBoneNode()
	{
		m_Type = VansAnimGraphNodeType::LayeredBlendPerBone;
		m_Name = "Layered Blend Per Bone";
		m_Mask.id = "inline-layer-mask";
		m_Mask.defaultWeight = 0.0f;
	}

	std::vector<AnimGraphPin> AnimGraphLayeredBlendPerBoneNode::GetPins() const
	{
		return {
			{ 0, "BasePose", AnimGraphPinType::Pose, AnimGraphPinKind::Input },
			{ 1, "OverlayPose", AnimGraphPinType::Pose, AnimGraphPinKind::Input },
			{ 2, "AdditivePoseMS", AnimGraphPinType::Pose, AnimGraphPinKind::Input },
			{ 0, "OutPose", AnimGraphPinType::Pose, AnimGraphPinKind::Output }
		};
	}

	AnimGraphPose AnimGraphLayeredBlendPerBoneNode::Evaluate(
		const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{
		const float weight = m_UseWeightParameter && ctx.parameters
			? [&]() { auto it = ctx.parameters->find(m_WeightParameter);
				return it != ctx.parameters->end() && it->second.type == AnimatorParamType::Float
					? it->second.floatVal : 0.0f; }()
			: m_FixedWeight;
		AnimGraphPose base = EvaluateInputPose(instance, GetNodeId(), 0, ctx);
		AnimGraphPose overlay = EvaluateInputPose(instance, GetNodeId(), 1, ctx, std::clamp(weight, 0.0f, 1.0f));
		if (ctx.preparePlayback)
		{
			if (m_ApplyAdditiveInput) EvaluateInputPose(instance, GetNodeId(), 2, ctx, std::clamp(weight, 0.0f, 1.0f));
			return PlaybackPlaceholder();
		}
		if (!base.valid || !overlay.valid || !ctx.skeleton) return base;
		const auto& runtime = instance.ResolveLayeredBlendRuntime(
			GetNodeId(), m_Mask, *ctx.skeleton);
		VansAnimationLayerDefinition definition;
		definition.id = "graph-layered-blend-per-bone";
		definition.kind = VansAnimationLayerKind::Overlay;
		definition.blendMode = m_BlendMode;
		definition.rotationSpace = m_MeshSpaceRotationOnly ? VansRotationBlendSpace::Mesh : m_RotationSpace;
		definition.linearRotationBlend = m_LinearRotationBlend;
		definition.curves = m_CurveBlendMode;
		definition.rootMotion = VansLayerRootMotionMode::Ignore;
		AnimGraphPose result = VansAnimationLayerMixer::ApplyLayer(
			std::move(base), overlay, definition, runtime.mask, *ctx.skeleton, runtime.bindPose, weight);
		if (m_ApplyAdditiveInput)
		{
			AnimGraphPose additive = EvaluateInputPose(instance, GetNodeId(), 2, ctx);
			if (additive.valid)
			{
				VansAnimationLayerDefinition additiveDefinition = definition;
				additiveDefinition.blendMode = VansLayerBlendMode::Additive;
				additiveDefinition.rotationSpace = VansRotationBlendSpace::Mesh;
				result = VansAnimationLayerMixer::ApplyLayer(
					std::move(result), additive, additiveDefinition, runtime.mask,
					*ctx.skeleton, runtime.bindPose, weight);
			}
		}
		return result;
	}

	std::vector<AnimGraphPin> AnimGraphSlotNode::GetPins() const
	{
		return {
			{ 0, "FallbackPose", AnimGraphPinType::Pose, AnimGraphPinKind::Input },
			{ 0, "OutPose", AnimGraphPinType::Pose, AnimGraphPinKind::Output }
		};
	}

	AnimGraphPose AnimGraphSlotNode::Evaluate(
		const AnimGraphContext& ctx,
		VansAnimGraphInstance& instance) const
	{
		const VansSlotPoseInputs* inputs = nullptr;
		if (ctx.slotPayloads)
		{
			const auto slot = ctx.slotPayloads->find(m_SlotId);
			if (slot != ctx.slotPayloads->end()) inputs = &slot->second;
		}
		float totalWeight = 0;
		bool unmaskedOverride = true;
		if (inputs) for (const auto& pose : inputs->poses)
		{
			if (!pose.valid) continue;
			if (!std::isfinite(pose.sourceWeight) || pose.sourceWeight < 0) return {};
			totalWeight += pose.sourceWeight;
			unmaskedOverride &= !pose.sourceAdditive && pose.sourceBoneMask.empty();
		}
		const float fallbackWeight = unmaskedOverride ? std::max(0.0f, 1-totalWeight) : 1.0f;
		AnimGraphPose fallback;
		if (m_EnableFallbackInput)
			fallback = EvaluateInputPose(instance, m_NodeId, 0, ctx, fallbackWeight);
		if (ctx.preparePlayback) return PlaybackPlaceholder();
		return BlendInputs(fallback, inputs, ctx.skeleton, m_LinearRotationBlend);
	}

	AnimGraphPose AnimGraphSlotNode::BlendInputs(
		const AnimGraphPose& fallback, const VansSlotPoseInputs* inputs,
		const Skeleton* skeleton, bool linearRotationBlend)
	{
		if (!inputs || inputs->poses.empty()) return fallback;
		float totalWeight = 0.0f;
		bool unmaskedOverride = true;
		for (const auto& pose : inputs->poses)
		{
			if (!pose.valid) continue;
			if (!std::isfinite(pose.sourceWeight) || pose.sourceWeight < 0.0f) return {};
			totalWeight += pose.sourceWeight;
			unmaskedOverride &= !pose.sourceAdditive && pose.sourceBoneMask.empty();
		}
		const float fallbackWeight = unmaskedOverride ? std::max(0.0f, 1.0f-totalWeight) : 1.0f;
		if (linearRotationBlend && unmaskedOverride)
		{
			constexpr float weightThreshold = .00001f;
			if (totalWeight <= weightThreshold) return fallback;
			VansAnimationFrameVector<VansPosePayload> poses;
			VansAnimationFrameVector<float> weights;
			const float denominator = !fallback.valid ? totalWeight
				: (totalWeight > 1+weightThreshold ? totalWeight : 1);
			for (const auto& pose : inputs->poses) if (pose.valid)
			{
				poses.push_back(pose); weights.push_back(pose.sourceWeight/denominator);
			}
			// 保留播放实例的顺序，最后加入基础姿态；不提前归一化中间四元数。
			if (fallback.valid && fallbackWeight > weightThreshold)
			{
				poses.push_back(fallback); weights.push_back(fallbackWeight);
			}
			auto result = VansAnimationLayerMixer::BlendWeighted(poses, weights);
			result.sourceWeight = fallback.valid ? fallback.sourceWeight : std::clamp(totalWeight, 0.0f, 1.0f);
			return result;
		}
		// 球面插值模式保留逐片段混合；播放器不再拥有第二套混合结果。
		AnimGraphPose combined;
		float accumulatedWeight = 0;
		for (const auto& pose : inputs->poses) if (pose.valid)
		{
			const float sum = accumulatedWeight+pose.sourceWeight;
			combined = combined.valid ? VansAnimationLayerMixer::BlendOverride(combined, pose,
				sum > 0 ? pose.sourceWeight/sum : 1) : pose;
			accumulatedWeight = sum;
		}
		if (!combined.valid) return fallback;
		combined.sourceWeight = std::clamp(accumulatedWeight, 0.0f, 1.0f);
		if (!fallback.valid) return combined;
		if (skeleton && (combined.sourceAdditive || !combined.sourceBoneMask.empty()))
		{
			VansCompiledBoneMask mask;
			mask.weights.assign(skeleton->bones.size(), 1.0f);
			if (combined.sourceBoneMask.size() == skeleton->bones.size())
				mask.weights.assign(combined.sourceBoneMask.begin(), combined.sourceBoneMask.end());
			mask.activeBones.reserve(mask.weights.size());
			for (std::size_t index = 0; index < mask.weights.size(); ++index)
				if (mask.weights[index] > 0.0f) mask.activeBones.push_back(static_cast<std::uint32_t>(index));
			mask.allZero = mask.activeBones.empty();
			mask.allOne = std::all_of(mask.weights.begin(), mask.weights.end(), [](float value) { return value >= 0.9999f; });
			mask.rootWeight = mask.weights.empty() ? 0.0f : mask.weights.front();
			mask.valid = true;
			VansAnimationLayerDefinition definition;
			definition.id = "TimelineSlot";
			definition.blendMode = combined.sourceAdditive ? VansLayerBlendMode::Additive : VansLayerBlendMode::Override;
			definition.rootMotion = VansLayerRootMotionMode::Override;
			definition.nodeTracks = VansLayerNodeTrackMode::Override;
			VansAnimationFrameVector<VansBoneTransform> referencePose;
			VansAnimationLayerMixer::BuildBindPose(*skeleton, referencePose);
			AnimGraphPose result = VansAnimationLayerMixer::ApplyLayer(
				fallback, combined, definition, mask, *skeleton, referencePose, 1.0f);
			result.sourceWeight = fallback.sourceWeight;
			return result;
		}
		auto result = VansAnimationLayerMixer::BlendOverride(fallback, combined, combined.sourceWeight);
		result.sourceWeight = fallback.sourceWeight;
		return result;
	}

	AnimGraphTargetPoseInputNode::AnimGraphTargetPoseInputNode()
	{
		m_Type = VansAnimGraphNodeType::TargetPoseInput;
		m_Name = "Target Pose Input";
	}

	std::vector<AnimGraphPin> AnimGraphTargetPoseInputNode::GetPins() const
	{
		return { { 0, "TargetPose", AnimGraphPinType::Pose, AnimGraphPinKind::Output } };
	}

	AnimGraphPose AnimGraphTargetPoseInputNode::Evaluate(
		const AnimGraphContext& ctx,
		VansAnimGraphInstance&) const
	{
		return ctx.targetPoseInput ? *ctx.targetPoseInput : AnimGraphPose{};
	}


	namespace
	{
		std::vector<AnimGraphPin> ProceduralPosePins()
		{
			return {
				{ 0, "InPose", AnimGraphPinType::Pose, AnimGraphPinKind::Input },
				{ 0, "OutPose", AnimGraphPinType::Pose, AnimGraphPinKind::Output }
			};
		}

	}

	AnimGraphPoseCheckpointNode::AnimGraphPoseCheckpointNode()
	{
		m_Type = VansAnimGraphNodeType::PoseCheckpoint;
		m_Name = "Pose Checkpoint";
	}
	std::vector<AnimGraphPin> AnimGraphPoseCheckpointNode::GetPins() const { return ProceduralPosePins(); }
	AnimGraphPose AnimGraphPoseCheckpointNode::Evaluate(
		const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{
		return AppendProceduralPose(instance, m_NodeId, ctx);
	}

	AnimGraphGoalNode::AnimGraphGoalNode()
	{
		m_Type = VansAnimGraphNodeType::Goal;
		m_Name = "Goal";
	}

	std::vector<AnimGraphPin> AnimGraphGoalNode::GetPins() const { return ProceduralPosePins(); }

	AnimGraphPose AnimGraphGoalNode::Evaluate(
		const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{
		return AppendProceduralPose(instance, m_NodeId, ctx);
	}

	AnimGraphAimConstraintNode::AnimGraphAimConstraintNode()
	{
		m_Type = VansAnimGraphNodeType::AimConstraint;
		m_Name = "Aim Constraint";
	}

	std::vector<AnimGraphPin> AnimGraphAimConstraintNode::GetPins() const { return ProceduralPosePins(); }

	AnimGraphPose AnimGraphAimConstraintNode::Evaluate(
		const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{
		return AppendProceduralPose(instance, m_NodeId, ctx);
	}

	AnimGraphGroundingNode::AnimGraphGroundingNode()
	{
		m_Type = VansAnimGraphNodeType::Grounding;
		m_Name = "Grounding";
	}

	std::vector<AnimGraphPin> AnimGraphGroundingNode::GetPins() const { return ProceduralPosePins(); }

	AnimGraphPose AnimGraphGroundingNode::Evaluate(
		const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{
		return AppendProceduralPose(instance, m_NodeId, ctx);
	}

	AnimGraphLimbIKNode::AnimGraphLimbIKNode()
	{
		m_Type = VansAnimGraphNodeType::LimbIK;
		m_Name = "Limb IK";
	}

	std::vector<AnimGraphPin> AnimGraphLimbIKNode::GetPins() const { return ProceduralPosePins(); }

	AnimGraphPose AnimGraphLimbIKNode::Evaluate(
		const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{
		return AppendProceduralPose(instance, m_NodeId, ctx);
	}

	AnimGraphRotationDistributionNode::AnimGraphRotationDistributionNode()
	{
		m_Type = VansAnimGraphNodeType::RotationDistribution;
		m_Name = "Rotation Distribution";
	}

	std::vector<AnimGraphPin> AnimGraphRotationDistributionNode::GetPins() const { return ProceduralPosePins(); }
	AnimGraphPose AnimGraphRotationDistributionNode::Evaluate(
		const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{
		return AppendProceduralPose(instance, m_NodeId, ctx);
	}

	AnimGraphChainIKNode::AnimGraphChainIKNode()
	{
		m_Type = VansAnimGraphNodeType::ChainIK;
		m_Name = "Chain IK";
	}

	std::vector<AnimGraphPin> AnimGraphChainIKNode::GetPins() const { return ProceduralPosePins(); }

	AnimGraphPose AnimGraphChainIKNode::Evaluate(
		const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{
		return AppendProceduralPose(instance, m_NodeId, ctx);
	}

	AnimGraphSplineIKNode::AnimGraphSplineIKNode()
	{
		m_Type = VansAnimGraphNodeType::SplineIK;
		m_Name = "Spline IK";
	}
	std::vector<AnimGraphPin> AnimGraphSplineIKNode::GetPins() const { return ProceduralPosePins(); }
	AnimGraphPose AnimGraphSplineIKNode::Evaluate(const AnimGraphContext& ctx, VansAnimGraphInstance& instance) const
	{ return AppendProceduralPose(instance, m_NodeId, ctx); }

}  // namespace VansGraphics
