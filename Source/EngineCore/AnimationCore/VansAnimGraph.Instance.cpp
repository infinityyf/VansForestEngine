#include "VansAnimGraph.h"
#include "VansAnimGraphPlayback.h"
#include "VansAnimationController.h"
#include "VansAnimationSampler.h"
#include "VansAnimationLayer.h"
#include "MotionMatching/VansMotionMatching.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <stdexcept>
#include <utility>
#include <unordered_map>
#include <unordered_set>

namespace VansGraphics
{
	using AnimGraphDetail::PlaybackPlaceholder;
	using AnimGraphDetail::RequiresStagedPlayback;
	using AnimGraphDetail::MapLoopMarkerTime;
	VansAnimGraphInstance::VansAnimGraphInstance(const VansAnimGraph& definition)
		: m_Definition(definition)
	{
		m_Definition.BuildExecutionPlan(m_ExecutionPlan, m_CompileError);
		m_EvaluationCache.reserve(m_ExecutionPlan.size());
		m_EvaluatedNodes.reserve(m_ExecutionPlan.size());
		m_EvaluatingNodes.reserve(m_ExecutionPlan.size());
		m_PreviousActiveNodes.reserve(m_ExecutionPlan.size());
		m_ActiveTimeScales.reserve(m_ExecutionPlan.size());
		m_HasActiveTimeScale.reserve(m_ExecutionPlan.size());
		for (int nodeId : m_ExecutionPlan)
		{
			const auto* node = m_Definition.GetNode(nodeId);
			m_UsesStagedPlayback = m_UsesStagedPlayback || (node && RequiresStagedPlayback(*node));
			if (node && node->GetType() == VansAnimGraphNodeType::BlendSpace2D)
			{
				const auto* blend = static_cast<const AnimGraphBlendSpace2DNode*>(node);
				if (blend->m_SynchronizeSamples)
					for (int i = 0; i < static_cast<int>(blend->m_Samples.size()); ++i)
						if (const auto* input = m_Definition.GetInputNode(nodeId, i))
							m_SynchronizedSampleOwners.emplace(input->GetNodeId(), nodeId);
			}
			m_EvaluationCache.try_emplace(nodeId);
			m_EvaluatedNodes.emplace(nodeId, false);
			m_EvaluatingNodes.emplace(nodeId, false);
			m_PreviousActiveNodes.emplace(nodeId, false);
			m_ActiveTimeScales.emplace(nodeId, 1.0f);
			m_HasActiveTimeScale.emplace(nodeId, false);
		}
		Reset();
	}

	VansAnimGraphInstance::~VansAnimGraphInstance() = default;

	const VansAnimGraphInstance::VansLayeredBlendRuntimeState&
	VansAnimGraphInstance::ResolveLayeredBlendRuntime(
		int nodeId, const VansBoneMaskAsset& mask, const Skeleton& skeleton)
	{
		auto found = m_LayeredBlendRuntimes.try_emplace(nodeId).first;
		VansLayeredBlendRuntimeState& runtime = found->second;
		const std::uint64_t signature = skeleton.signature != 0
			? skeleton.signature
			: skeleton.ComputeSignature();
		if (!runtime.initialized || runtime.skeletonSignature != signature)
		{
			VansCompiledBoneMask compiledMask = VansBoneMaskCompiler::Compile(mask, skeleton);
			VansAnimationFrameVector<VansBoneTransform> bindPose{
				std::pmr::new_delete_resource() };
			VansAnimationLayerMixer::BuildBindPose(skeleton, bindPose);

			runtime.skeletonSignature = signature;
			runtime.mask = std::move(compiledMask);
			runtime.bindPose = std::move(bindPose);
			runtime.initialized = true;
		}
		return runtime;
	}

	AnimGraphPose VansAnimGraphInstance::Evaluate(const AnimGraphContext& inputContext)
	{
		m_StateMachineEvents.clear();
		AnimGraphContext ctx = inputContext;
		if (ctx.inputDeltaTime < 0) ctx.inputDeltaTime = ctx.deltaTime;
		if (!IsCompiled())
			return {};
		ctx.stagedPlayback = m_UsesStagedPlayback;
		if (m_UsesStagedPlayback)
		{
			m_InitializedThisFrame.clear();
			m_PlaybackEdges.clear(); m_PlaybackWeights.clear(); m_PlayerDeltaTimes.clear();
			m_PreparedSampleWeights.clear(); m_SyncFollowers.clear(); m_CachedPoses.clear();
			for (int nodeId : m_ExecutionPlan) { m_EvaluatedNodes[nodeId] = false; m_EvaluatingNodes[nodeId] = false; }
			if (!m_InitializedNodes.count(m_Definition.GetOutputNodeId()))
				InitializeSubgraph(m_Definition.GetOutputNodeId());
			ctx.preparePlayback = true;
			EvaluateNode(m_Definition.GetOutputNodeId(), ctx);
			RouteInertializationRequests();
			TickSyncGroups(ctx);
			ctx.preparePlayback = false;
		}
		m_CachedPoses.clear();
		for (int nodeId : m_ExecutionPlan)
		{
			m_EvaluatedNodes[nodeId] = false;
			m_EvaluatingNodes[nodeId] = false;
		}
		// Resolve named cache writers before the output pull so an independent
		// UseCachedPose branch observes the same frame's pose.
		for (int nodeId : m_ExecutionPlan)
		{
			const VansAnimGraphNode* node = m_Definition.GetNode(nodeId);
			if (!m_UsesStagedPlayback && node && node->GetType() == VansAnimGraphNodeType::SaveCachedPose)
				EvaluateNode(nodeId, ctx);
		}
		AnimGraphPose result = EvaluateNode(m_Definition.GetOutputNodeId(), ctx);
		// State lifecycle notifications belong to the update, not to blended poses.
		// Publish once, after evaluation, in update order and before sampled clip events.
		result.events.insert(result.events.begin(), m_StateMachineEvents.begin(), m_StateMachineEvents.end());
		for (int nodeId : m_ExecutionPlan)
			m_PreviousActiveNodes[nodeId] = m_EvaluatedNodes[nodeId];
		return result;
	}

	AnimGraphPose VansAnimGraphInstance::EvaluateFrame(const AnimGraphContext& ctx)
	{
		AdvanceTime(ctx.deltaTime, ctx);
		return Evaluate(ctx);
	}

	void VansAnimGraphInstance::QueueStateMachineEvent(int nodeId, std::string_view name)
	{
		if (name.empty()) return;
		VansAnimationEventSample event;
		event.id = VansAnimationStableId(name);
		event.name = name; // immutable graph definition owns this string
		event.sourceNodeId = static_cast<std::uint64_t>(nodeId);
		m_StateMachineEvents.push_back(event);
	}

	AnimGraphPose VansAnimGraphInstance::EvaluateNode(int nodeId, const AnimGraphContext& ctx)
	{
		auto evaluated = m_EvaluatedNodes.find(nodeId);
		if (evaluated == m_EvaluatedNodes.end())
			return {};
		if (evaluated->second)
			return m_EvaluationCache.at(nodeId);
		if (m_EvaluatingNodes[nodeId])
			return {};
		m_EvaluatingNodes[nodeId] = true;

		const VansAnimGraphNode* node = m_Definition.GetNode(nodeId);
		if (ctx.preparePlayback && node)
		{
			m_PlayerDeltaTimes[nodeId] = ctx.deltaTime;
			// 权重恢复本身不初始化播放器；状态机重新相关时才重新进入默认状态。
			if (node->GetType() == VansAnimGraphNodeType::StateMachine
				&& m_UpdatedNodes.count(nodeId) && !m_PreviousActiveNodes[nodeId]
				&& !m_InitializedThisFrame.count(nodeId)) InitializeSubgraph(nodeId);
			if (node->GetType() == VansAnimGraphNodeType::Clip)
			{
				const auto& clip = *static_cast<const AnimGraphClipNode*>(node);
				if (clip.m_SyncGroup.empty() && !clip.HasExplicitSampleTime() && !m_SynchronizedSampleOwners.count(nodeId))
				{
					auto& clock = GetClipState(nodeId);
					clip.AdvancePlayback(clock, ctx.deltaTime, ctx);
				}
			}
		}
		AnimGraphPose result = node ? node->Evaluate(ctx, *this) : AnimGraphPose{};
		if (ctx.preparePlayback) m_UpdatedNodes.insert(nodeId);
		if (!ctx.preparePlayback && m_SyncFollowers.count(nodeId)) result.events.clear();
		m_EvaluatingNodes[nodeId] = false;
		m_EvaluationCache.at(nodeId) = result;
		m_EvaluatedNodes[nodeId] = true;
		return m_EvaluationCache.at(nodeId);
	}

	AnimGraphPose VansAnimGraphInstance::EvaluateInput(
		int nodeId, int inputPinIndex, const AnimGraphContext& ctx, float weight)
	{
		const VansAnimGraphNode* input = m_Definition.GetInputNode(nodeId, inputPinIndex);
		return input ? EvaluateWeightedNode(nodeId, input->GetNodeId(), weight, ctx) : AnimGraphPose{};
	}

	AnimGraphPose VansAnimGraphInstance::EvaluateWeightedNode(int parentId, int nodeId, float weight, const AnimGraphContext& ctx)
	{
		if (ctx.stagedPlayback && (!std::isfinite(weight) || weight <= .00001f))
			return ctx.preparePlayback ? PlaybackPlaceholder() : AnimGraphPose{};
		if (ctx.preparePlayback && parentId >= 0) m_PlaybackEdges[parentId].push_back({nodeId, weight});
		return EvaluateNode(nodeId, ctx);
	}

	void VansAnimGraphInstance::InitializeSubgraph(int nodeId)
	{
		if (!m_UsesStagedPlayback) return;
		std::unordered_set<int> visited;
		auto initialize = [&](auto&& self, int id) -> void
		{
			const auto* node = m_Definition.GetNode(id);
			if (!node || !visited.insert(id).second) return;
			// UE SaveCachedPose: 初始化计数一致且尚未更新过/仍相关时，拦截状态进入的重置。
			if (node->GetType() == VansAnimGraphNodeType::SaveCachedPose && m_InitializedNodes.count(id)
				&& (!m_UpdatedNodes.count(id) || m_PreviousActiveNodes[id] || m_EvaluatedNodes[id])) return;
			m_InitializedNodes.insert(id);
			m_InitializedThisFrame.insert(id);
			m_ClipStates.erase(id);
			m_BlendSpaceStates.erase(id);
			m_BlendAlphaStates.erase(id);
			m_InertializationStates.erase(id);
			if (node->GetType() == VansAnimGraphNodeType::StateMachine)
			{
				const auto previous = m_StateMachineStates.find(id);
				const float recordedWeight = previous == m_StateMachineStates.end() ? 0.0f : previous->second.recordedWeight;
				m_StateMachineStates.erase(id);
				const auto& machine = *static_cast<const AnimGraphStateMachineNode*>(node);
				GetStateMachineState(id, machine).recordedWeight = recordedWeight;
				for (const auto& state : machine.m_States)
					if (state.name == machine.m_DefaultStateName && state.poseNodeId >= 0) self(self, state.poseNodeId);
				return;
			}
			if (node->GetType() == VansAnimGraphNodeType::UseCachedPose)
			{
				const auto& name = static_cast<const AnimGraphUseCachedPoseNode*>(node)->m_CacheName;
				for (const auto& [writerId, writer] : m_Definition.GetNodes())
					if (writer->GetType() == VansAnimGraphNodeType::SaveCachedPose
						&& static_cast<const AnimGraphSaveCachedPoseNode*>(writer.get())->m_CacheName == name)
					{ self(self, writerId); break; }
			}
			for (const auto& link : m_Definition.GetLinks())
				if (link.toNodeId == id) self(self, link.fromNodeId);
		};
		initialize(initialize, nodeId);
	}

	void VansAnimGraphInstance::RouteInertializationRequests()
	{
		// 沿本帧有效路径查找最近的下游接收器；缓存读分支也转发被跳过更新的请求。
		std::set<std::pair<int,int>> visited;
		auto route = [&](auto&& self, int id, int receiver) -> void
		{
			if (!visited.emplace(id, receiver).second) return;
			const auto* node = m_Definition.GetNode(id);
			if (node && node->GetType() == VansAnimGraphNodeType::Inertialization) receiver = id;
			if (receiver >= 0)
				if (const auto machine = m_StateMachineStates.find(id); machine != m_StateMachineStates.end())
				{
					auto& requests = m_InertializationStates[receiver].requests;
					requests.insert(requests.end(), machine->second.inertialRequests.begin(), machine->second.inertialRequests.end());
				}
			for (const auto& edge : m_PlaybackEdges[id]) self(self, edge.child, receiver);
		};
		route(route, m_Definition.GetOutputNodeId(), -1);
	}

	void VansAnimGraphInstance::TickSyncGroups(const AnimGraphContext& ctx)
	{
		if (!ctx.clips) return;
		for (int id : m_ExecutionPlan)
		{
			const auto* node = m_Definition.GetNode(id);
			if (!m_EvaluatedNodes[id] || !node || node->GetType() != VansAnimGraphNodeType::Clip) continue;
			auto& clock = GetClipState(id);
			if (clock.startPositionPending) static_cast<const AnimGraphClipNode*>(node)->AdvancePlayback(clock, 0, ctx);
		}
		// 缓存子图取最高有效路径权重；重复引用不能重复推进播放器。
		auto propagate = [&](auto&& self, int id, float weight) -> void
		{
			if (weight <= .00001f || weight <= m_PlaybackWeights[id]) return;
			m_PlaybackWeights[id] = weight;
			for (const auto& edge : m_PlaybackEdges[id]) self(self, edge.child, weight * edge.weight);
		};
		propagate(propagate, m_Definition.GetOutputNodeId(), 1);
		// 与 UE 的权重双缓冲一致：本帧条件读取旧记录，更新后才发布本帧权重。
		for (auto& [id, machine] : m_StateMachineStates)
		{
			const auto weight = m_PlaybackWeights.find(id);
			machine.recordedWeight = weight == m_PlaybackWeights.end() ? 0.0f : weight->second;
		}
		std::unordered_map<std::string, std::vector<int>> groups;
		auto groupName = [&](int id) -> std::string
		{
			const auto* node = m_Definition.GetNode(id);
			if (node->GetType() == VansAnimGraphNodeType::Clip) return static_cast<const AnimGraphClipNode*>(node)->m_SyncGroup;
			if (node->GetType() == VansAnimGraphNodeType::BlendSpace2D) return static_cast<const AnimGraphBlendSpace2DNode*>(node)->m_SyncGroup;
			return {};
		};
		auto sampleNode = [&](int id, bool markedOnly) -> const AnimGraphClipNode*
		{
			const auto* node = m_Definition.GetNode(id);
			if (node->GetType() == VansAnimGraphNodeType::Clip) return static_cast<const AnimGraphClipNode*>(node);
			const auto found = m_PreparedSampleWeights.find(id);
			if (found == m_PreparedSampleWeights.end()) return nullptr;
			const AnimGraphClipNode* best = nullptr;
			float weight = 0;
			for (int i = 0; i < static_cast<int>(found->second.size()); ++i)
			{
				const auto* clip = static_cast<const AnimGraphClipNode*>(m_Definition.GetInputNode(id, i));
				const auto asset = ctx.clips->find(clip->m_ClipName);
				if (asset == ctx.clips->end() || (markedOnly && asset->second.syncMarkers.empty())) continue;
				if (found->second[i] > weight) { weight = found->second[i]; best = clip; }
			}
			return best;
		};
		for (int id : m_ExecutionPlan)
		{
			if (m_PlaybackWeights[id] <= .00001f) continue;
			const auto name = groupName(id);
			if (!name.empty()) groups[name].push_back(id);
			else if (m_PreparedSampleWeights.count(id))
			{
				AnimGraphContext playerContext = ctx; playerContext.deltaTime = m_PlayerDeltaTimes[id];
				const auto& weights = m_PreparedSampleWeights.at(id);
				VansAnimationFrameVector<float> frameWeights; frameWeights.assign(weights.begin(), weights.end());
				static_cast<const AnimGraphBlendSpace2DNode*>(m_Definition.GetNode(id))->SynchronizeSampleTimes(
					playerContext, *this, frameWeights);
			}
		}
		std::unordered_map<std::string, VansAnimGraphSyncGroupState> nextGroups;
		for (auto& [name, players] : groups)
		{
			std::stable_sort(players.begin(), players.end(), [&](int a, int b) { return m_PlaybackWeights[a] > m_PlaybackWeights[b]; });
			const auto external = m_ExternalSyncGroups.find(name);
			if (external != m_ExternalSyncGroups.end())
			{
				const auto source = ctx.clips->find(external->second.leaderClip);
				if (source != ctx.clips->end() && source->second.duration > 0)
				{
					const auto& leaderClip = source->second;
					bool markerSync = !leaderClip.syncMarkers.empty();
					for (int player : players)
					{
						const auto* sample = sampleNode(player, true);
						if (!sample || !sample->ResolveLoop(ctx)) { markerSync = false; break; }
						const auto asset = ctx.clips->find(sample->m_ClipName);
						float mapped = 0;
						if (asset == ctx.clips->end() || asset->second.syncMarkers.empty()
							|| !MapLoopMarkerTime(leaderClip, asset->second, 0, mapped))
						{ markerSync = false; break; }
					}
					auto follow = [&](const AnimGraphClipNode& sample)
					{
						const auto asset = ctx.clips->find(sample.m_ClipName);
						if (asset == ctx.clips->end()) return;
						auto& clock = GetClipState(sample.GetNodeId());
						if (!markerSync
							|| !MapLoopMarkerTime(leaderClip, asset->second,
								external->second.previousTime, clock.previousTime)
							|| !MapLoopMarkerTime(leaderClip, asset->second,
								external->second.currentTime, clock.currentTime))
						{
							clock.previousTime = external->second.previousTime / leaderClip.duration * asset->second.duration;
							clock.currentTime = external->second.currentTime / leaderClip.duration * asset->second.duration;
						}
						clock.startPositionPending = false;
						clock.looping = sample.ResolveLoop(ctx);
						if (!clock.looping)
						{
							clock.previousTime = std::clamp(clock.previousTime, 0.0f, asset->second.duration);
							clock.currentTime = std::clamp(clock.currentTime, 0.0f, asset->second.duration);
						}
					};
					for (int player : players)
					{
						m_SyncFollowers[player] = true;
						if (m_PreparedSampleWeights.count(player))
						{
							auto& state = m_BlendSpaceStates[player];
							state.playbackInitialized = true; state.activeSamples.clear(); state.markerLeader = -1;
							const auto* highest = sampleNode(player, false);
							const auto* marked = sampleNode(player, true);
							for (int i = 0; i < static_cast<int>(m_PreparedSampleWeights[player].size()); ++i)
							{
								if (m_PreparedSampleWeights[player][i] <= 0) continue;
								const auto* sample = static_cast<const AnimGraphClipNode*>(m_Definition.GetInputNode(player, i));
								follow(*sample); state.activeSamples.push_back(i);
								if (markerSync && sample == marked) state.markerLeader = i;
								if (sample == highest)
								{
									const float duration = ctx.clips->at(sample->m_ClipName).duration;
									state.normalizedTime = VansAnimationSampler::ResolveSampleTime(
										GetClipState(sample->GetNodeId()).currentTime, 0, duration, true) / duration;
								}
							}
						}
						else if (const auto* sample = sampleNode(player, false)) follow(*sample);
					}
					nextGroups[name] = {players.front(), external->second.leaderClip,
						external->second.previousTime, external->second.currentTime};
					continue;
				}
			}
			const int leader = players.front();
			const auto* leaderSample = sampleNode(leader, true);
			if (!leaderSample) leaderSample = sampleNode(leader, false);
			if (!leaderSample) continue;
			const auto leaderAsset = ctx.clips->find(leaderSample->m_ClipName);
			if (leaderAsset == ctx.clips->end() || leaderAsset->second.duration <= 0) continue;
			const auto& leaderClip = leaderAsset->second;
			bool markerSync = leaderSample->ResolveLoop(ctx) && !leaderClip.syncMarkers.empty();
			for (int player : players)
			{
				const auto* sample = sampleNode(player, true);
				if (!sample) continue;
				markerSync = markerSync && sample->ResolveLoop(ctx);
				const auto asset = ctx.clips->find(sample->m_ClipName);
				float ignored;
				if (asset != ctx.clips->end() && !asset->second.syncMarkers.empty())
					markerSync = markerSync && MapLoopMarkerTime(leaderClip, asset->second, 0, ignored);
			}
			const auto previousGroup = m_SyncGroups.find(name);
			if (markerSync && previousGroup != m_SyncGroups.end())
			{
				const auto source = ctx.clips->find(previousGroup->second.leaderClip);
				float mapped;
				if (source != ctx.clips->end() && MapLoopMarkerTime(source->second, leaderClip, previousGroup->second.currentTime, mapped))
				{
					auto& leaderClock = GetClipState(leaderSample->GetNodeId());
					leaderClock.currentTime = mapped;
					leaderClock.startPositionPending = false;
					if (m_PreparedSampleWeights.count(leader))
					{
						auto& state = m_BlendSpaceStates[leader];
						state.playbackInitialized = true;
						state.normalizedTime = VansAnimationSampler::ResolveSampleTime(mapped, 0, leaderClip.duration, true)/leaderClip.duration;
						for (int i = 0; i < static_cast<int>(m_PreparedSampleWeights[leader].size()); ++i)
							if (m_Definition.GetInputNode(leader, i) == leaderSample)
							{ state.markerLeader = i; state.activeSamples.push_back(i); break; }
					}
				}
			}
			if (m_PreparedSampleWeights.count(leader))
			{
				AnimGraphContext playerContext = ctx; playerContext.deltaTime = m_PlayerDeltaTimes[leader];
				const auto& weights = m_PreparedSampleWeights.at(leader);
				VansAnimationFrameVector<float> frameWeights; frameWeights.assign(weights.begin(), weights.end());
				static_cast<const AnimGraphBlendSpace2DNode*>(m_Definition.GetNode(leader))->SynchronizeSampleTimes(
					playerContext, *this, frameWeights, markerSync);
			}
			else
			{
				auto& clock = GetClipState(leader);
				leaderSample->AdvancePlayback(clock, m_PlayerDeltaTimes[leader], ctx, true);
			}
			const auto leaderClock = GetClipState(leaderSample->GetNodeId());
			nextGroups[name] = {leader, leaderSample->m_ClipName, leaderClock.previousTime, leaderClock.currentTime};
			auto follow = [&](const AnimGraphClipNode& sample)
			{
				const auto asset = ctx.clips->find(sample.m_ClipName);
				if (asset == ctx.clips->end()) return;
				auto& clock = GetClipState(sample.GetNodeId());
				if (!markerSync || !MapLoopMarkerTime(leaderClip, asset->second, leaderClock.previousTime, clock.previousTime)
					|| !MapLoopMarkerTime(leaderClip, asset->second, leaderClock.currentTime, clock.currentTime))
				{
					clock.previousTime = leaderClock.previousTime / leaderClip.duration * asset->second.duration;
					clock.currentTime = leaderClock.currentTime / leaderClip.duration * asset->second.duration;
				}
				clock.startPositionPending = false;
				clock.looping = sample.ResolveLoop(ctx);
				if (!clock.looping)
				{
					clock.previousTime = std::clamp(clock.previousTime, 0.0f, asset->second.duration);
					clock.currentTime = std::clamp(clock.currentTime, 0.0f, asset->second.duration);
				}
			};
			for (size_t p = 1; p < players.size(); ++p)
			{
				const int player = players[p]; m_SyncFollowers[player] = true;
				if (m_PreparedSampleWeights.count(player))
				{
					auto& state = m_BlendSpaceStates[player];
					state.playbackInitialized = true; state.activeSamples.clear(); state.markerLeader = -1;
					const auto* highest = sampleNode(player, false);
					const auto* marked = sampleNode(player, true);
					for (int i = 0; i < static_cast<int>(m_PreparedSampleWeights[player].size()); ++i)
					{
						if (m_PreparedSampleWeights[player][i] <= 0) continue;
						const auto* sample = static_cast<const AnimGraphClipNode*>(m_Definition.GetInputNode(player, i));
						follow(*sample); state.activeSamples.push_back(i);
						if (markerSync && sample == marked) state.markerLeader = i;
						if (sample == highest)
						{
							const float duration = ctx.clips->at(sample->m_ClipName).duration;
							state.normalizedTime = VansAnimationSampler::ResolveSampleTime(GetClipState(sample->GetNodeId()).currentTime, 0, duration, true)/duration;
						}
					}
				}
				else if (const auto* sample = sampleNode(player, false)) follow(*sample);
			}
		}
		m_SyncGroups = std::move(nextGroups);
		// 下一帧过渡规则读取本帧实际更新的最高权重Clip，而非状态经过时间。
		for (auto& [id, runtime] : m_StateMachineStates)
		{
			if (!m_EvaluatedNodes[id]) continue;
			const auto& machine = *static_cast<const AnimGraphStateMachineNode*>(m_Definition.GetNode(id));
			for (const auto& state : machine.m_States)
			{
				if (state.conduit) continue;
				if (std::none_of(machine.m_Transitions.begin(), machine.m_Transitions.end(), [&](const auto& transition)
					{ return (transition.requireRelevantClipFinished || transition.automaticRemainingTime) && (transition.fromState == state.name || transition.fromState == "*"); })) continue;
				if (state.poseNodeId < 0)
				{
					const auto clip = ctx.clips->find(state.clipName);
					if (clip != ctx.clips->end() && runtime.stateTimes.count(state.name))
						runtime.relevantClipRemaining[state.name] = std::max(0.0f, clip->second.duration - VansAnimationSampler::ResolveSampleTime(runtime.stateTimes.at(state.name),0,clip->second.duration,state.loop));
					continue;
				}
				float bestWeight = 0, remaining = 0;
				auto find = [&](auto&& self, int nodeId, float weight) -> void
				{
					if (weight <= .00001f) return;
					const auto* node = m_Definition.GetNode(nodeId);
					// 状态外缓存播放器不属于该状态的 Relevant Asset Player 集合。
					if (node && (node->GetType() == VansAnimGraphNodeType::SaveCachedPose || node->GetType() == VansAnimGraphNodeType::UseCachedPose)) return;
					if (node && node->GetType() == VansAnimGraphNodeType::Clip && weight > bestWeight)
					{
						const auto& clipNode = *static_cast<const AnimGraphClipNode*>(node);
						const auto clip = ctx.clips->find(clipNode.m_ClipName);
						if (clip != ctx.clips->end())
						{
							float sampleTime = 0.0f;
							if (clipNode.HasExplicitSampleTime())
							{
								float explicitTime = clipNode.m_SampleTime;
								if (!clipNode.m_SampleTimeParameter.empty())
								{
								// 显式采样播放器同样参加状态相关性；不推进时钟，但保留源资产剩余时间。
								if (!ctx.parameters) return;
								const auto parameter = ctx.parameters->find(clipNode.m_SampleTimeParameter);
								if (parameter == ctx.parameters->end() || parameter->second.type != AnimatorParamType::Float
									|| !std::isfinite(parameter->second.floatVal)) return;
								explicitTime = parameter->second.floatVal;
								}
								sampleTime = std::clamp(explicitTime, 0.0f, clip->second.duration);
							}
							else
							{
								if (!m_ClipStates.count(nodeId)) return;
								sampleTime = VansAnimationSampler::ResolveSampleTime(
									m_ClipStates.at(nodeId).currentTime, 0, clip->second.duration, clipNode.ResolveLoop(ctx));
								if (!clipNode.m_LoopParameter.empty() && m_ClipStates.at(nodeId).currentTime == clip->second.duration)
									sampleTime = clip->second.duration;
							}
							bestWeight = weight;
							remaining = std::max(0.0f, clip->second.duration - sampleTime);
						}
					}
					for (const auto& edge : m_PlaybackEdges[nodeId]) self(self, edge.child, weight*edge.weight);
				};
				find(find, state.poseNodeId, 1);
				if (bestWeight > 0) runtime.relevantClipRemaining[state.name] = remaining;
			}
		}
	}

	void VansAnimGraphInstance::AdvanceTime(float deltaTime, const AnimGraphContext& ctx)
	{
		// 分阶段图只推进本帧真正参与更新的播放器；不能提前推进上一帧已退出的节点。
		if (!IsCompiled() || m_UsesStagedPlayback)
			return;

		for (int nodeId : m_ExecutionPlan)
			m_HasActiveTimeScale[nodeId] = false;
		auto resolveTimeScale = [&](auto&& self, int nodeId, float scale) -> void
		{
			auto active = m_PreviousActiveNodes.find(nodeId);
			if (active == m_PreviousActiveNodes.end() || !active->second)
				return;
			if (m_HasActiveTimeScale[nodeId])
				return; // Conflicting structural paths are rejected by BuildExecutionPlan.
			m_HasActiveTimeScale[nodeId] = true;
			m_ActiveTimeScales[nodeId] = scale;
			const VansAnimGraphNode* node = m_Definition.GetNode(nodeId);
			if (!node)
				return;
			float inputScale = scale;
			if (node->GetType() == VansAnimGraphNodeType::SpeedScale)
			{
				const auto* speedNode = static_cast<const AnimGraphSpeedScaleNode*>(node);
				float speed = speedNode->m_FixedSpeed;
				if (speedNode->m_UseParam && ctx.parameters)
				{
					auto parameter = ctx.parameters->find(speedNode->m_ParamName);
					if (parameter != ctx.parameters->end()
					    && parameter->second.type == AnimatorParamType::Float)
						speed = parameter->second.floatVal;
				}
				inputScale *= speed;
			}
			if (node->GetType() == VansAnimGraphNodeType::StateMachine)
			{
				const auto* stateMachine = static_cast<const AnimGraphStateMachineNode*>(node);
				const auto& runtime = GetStateMachineState(nodeId, *stateMachine);
				auto propagateStatePose = [&](const std::string& stateName)
				{
					for (const AnimatorState& state : stateMachine->m_States)
					{
						if (state.name != stateName || state.poseNodeId < 0)
							continue;
						float stateScale = state.speed;
						if (!state.speedParameter.empty() && ctx.parameters)
						{
							auto parameter = ctx.parameters->find(state.speedParameter);
							if (parameter != ctx.parameters->end()
								&& parameter->second.type == AnimatorParamType::Float)
								stateScale *= parameter->second.floatVal;
						}
						self(self, state.poseNodeId, inputScale * stateScale);
						break;
					}
				};
				propagateStatePose(runtime.currentStateName);
				for (const auto& active : runtime.activeTransitions)
				{
					propagateStatePose(active.previousStateName);
					propagateStatePose(active.nextStateName);
				}
			}
			for (const AnimGraphLink& link : m_Definition.GetLinks())
				if (link.toNodeId == nodeId)
					self(self, link.fromNodeId, inputScale);
		};
		resolveTimeScale(resolveTimeScale, m_Definition.GetOutputNodeId(), 1.0f);

		for (int nodeId : m_ExecutionPlan)
		{
			if (!m_PreviousActiveNodes[nodeId])
				continue;
			const VansAnimGraphNode* node = m_Definition.GetNode(nodeId);
			if (!node)
				continue;
			if (node->GetType() == VansAnimGraphNodeType::Clip)
			{
				const auto* clipNode = static_cast<const AnimGraphClipNode*>(node);
				if (clipNode->HasExplicitSampleTime() || !clipNode->m_SyncGroup.empty() || m_SynchronizedSampleOwners.count(nodeId))
					continue;
				VansAnimGraphClipRuntimeState& state = GetClipState(nodeId);
				const float timeScale = m_HasActiveTimeScale[nodeId]
					? m_ActiveTimeScales[nodeId] : 1.0f;
				clipNode->AdvancePlayback(state, deltaTime * timeScale, ctx);
				continue;
			}
			// 状态机在 Evaluate 中按最终激活状态推进并保留完整事件区间；此处只推进独立 Clip。
		}
	}

	void VansAnimGraphInstance::Reset()
	{
		m_InitializedNodes.clear(); m_UpdatedNodes.clear(); m_InitializedThisFrame.clear();
		m_ClipStates.clear();
		m_StateMachineStates.clear();
		m_BlendSpaceStates.clear();
		m_BlendAlphaStates.clear();
		m_EnumBlendStates.clear();
		m_InertializationStates.clear();
		m_SyncGroups.clear(); m_ExternalSyncGroups.clear(); m_SyncFollowers.clear();
		m_CachedPoses.clear();
		m_PoseSnapshots.clear();
		m_PoseHistoryStates.clear();
		for (int nodeId : m_ExecutionPlan)
		{
			m_EvaluationCache[nodeId] = {};
			m_EvaluatedNodes[nodeId] = false;
			m_EvaluatingNodes[nodeId] = false;
			m_PreviousActiveNodes[nodeId] = false;
		}
	}

	bool VansAnimGraphInstance::PlayState(const std::string& stateName)
	{
		if (m_UsesStagedPlayback && !m_InitializedNodes.count(m_Definition.GetOutputNodeId()))
			InitializeSubgraph(m_Definition.GetOutputNodeId());
		for (int nodeId : m_ExecutionPlan)
		{
			const VansAnimGraphNode* node = m_Definition.GetNode(nodeId);
			if (!node || node->GetType() != VansAnimGraphNodeType::StateMachine)
				continue;
			const auto* stateMachine = static_cast<const AnimGraphStateMachineNode*>(node);
			for (const AnimatorState& state : stateMachine->m_States)
			{
				if (state.name != stateName)
					continue;
				VansAnimGraphStateMachineRuntimeState& runtime =
					GetStateMachineState(nodeId, *stateMachine);
				runtime.currentStateName = stateName;
				runtime.currentStateElapsedTime = 0.0f;
				runtime.activeTransitions.clear();
					runtime.stateTimes[stateName] = state.startTime;
					runtime.previousStateTimes[stateName] = state.startTime;
					m_PreviousActiveNodes[nodeId] = true;
					if (state.poseNodeId >= 0) InitializeSubgraph(state.poseNodeId);
					return true;
			}
		}
		return false;
	}

	void VansAnimGraphInstance::SetCachedPose(const std::string& name,
	                                           const AnimGraphPose& pose)
	{
		if (!name.empty())
			m_CachedPoses[name] = pose;
	}

	const AnimGraphPose* VansAnimGraphInstance::FindCachedPose(const std::string& name) const
	{
		auto it = m_CachedPoses.find(name);
		return it == m_CachedPoses.end() ? nullptr : &it->second;
	}

	bool VansAnimGraphInstance::SetPoseSnapshot(
		const std::string& name, const std::vector<VansBoneTransform>& localPose)
	{
		if (name.empty() || localPose.empty()) return false;
		m_PoseSnapshots[name] = localPose;
		return true;
	}

	const std::vector<VansBoneTransform>* VansAnimGraphInstance::FindPoseSnapshot(
		const std::string& name) const
	{
		const auto it = m_PoseSnapshots.find(name);
		return it == m_PoseSnapshots.end() ? nullptr : &it->second;
	}

	std::string VansAnimGraphInstance::GetCurrentStateName() const
	{
		for (int nodeId : m_ExecutionPlan)
		{
			auto it = m_StateMachineStates.find(nodeId);
			if (it != m_StateMachineStates.end() && !it->second.currentStateName.empty())
				return it->second.currentStateName;
		}
		return {};
	}

	std::string VansAnimGraphInstance::GetActiveStatePath() const
	{
		std::string path;
		for (int nodeId : m_ExecutionPlan)
		{
			const VansAnimGraphNode* node = m_Definition.GetNode(nodeId);
			if (!node || node->GetType() != VansAnimGraphNodeType::StateMachine)
				continue;
			auto runtimeIt = m_StateMachineStates.find(nodeId);
			if (runtimeIt == m_StateMachineStates.end()
				|| runtimeIt->second.currentStateName.empty())
				continue;
			if (!path.empty())
				path += " | ";
			path += node->GetName();
			path += ":";
			path += runtimeIt->second.currentStateName;
			for (auto active = runtimeIt->second.activeTransitions.rbegin(); active != runtimeIt->second.activeTransitions.rend(); ++active)
			{
				path += "<-";
				path += active->previousStateName;
			}
		}
		return path;
	}

	float VansAnimGraphInstance::GetPrimaryPlaybackTime() const
	{
		for (int nodeId : m_ExecutionPlan)
		{
			auto stateMachineIt = m_StateMachineStates.find(nodeId);
			if (stateMachineIt != m_StateMachineStates.end())
			{
				auto timeIt = stateMachineIt->second.stateTimes.find(
					stateMachineIt->second.currentStateName);
				if (timeIt != stateMachineIt->second.stateTimes.end())
					return timeIt->second;
			}
			auto clipIt = m_ClipStates.find(nodeId);
			if (clipIt != m_ClipStates.end())
				return clipIt->second.currentTime;
		}
		return 0.0f;
	}

	const std::string& VansAnimGraphInstance::GetPrimaryClipName() const
	{
		for (int nodeId : m_ExecutionPlan)
		{
			const VansAnimGraphNode* node = m_Definition.GetNode(nodeId);
			if (!node)
				continue;
			if (node->GetType() == VansAnimGraphNodeType::StateMachine)
			{
				auto runtimeIt = m_StateMachineStates.find(nodeId);
				if (runtimeIt == m_StateMachineStates.end())
					continue;
				const auto* stateMachine = static_cast<const AnimGraphStateMachineNode*>(node);
				for (const AnimatorState& state : stateMachine->m_States)
					if (state.name == runtimeIt->second.currentStateName)
						return state.clipName;
			}
			if (node->GetType() == VansAnimGraphNodeType::Clip
			    && m_ClipStates.find(nodeId) != m_ClipStates.end())
				return static_cast<const AnimGraphClipNode*>(node)->m_ClipName;
		}
		static const std::string empty;
		return empty;
	}

	bool VansAnimGraphInstance::SetPrimaryPlaybackTime(float time, const std::string& stateName)
	{
		if (!std::isfinite(time))
			return false;
		// A Graph Set may hand off phase before its incoming graph has evaluated.
		// Initialize the staged graph first; otherwise its first Evaluate clears
		// the clip clock that receives the handoff time below.
		if (m_UsesStagedPlayback
			&& !m_InitializedNodes.count(m_Definition.GetOutputNodeId()))
			InitializeSubgraph(m_Definition.GetOutputNodeId());
		for (int nodeId : m_ExecutionPlan)
		{
			const VansAnimGraphNode* node = m_Definition.GetNode(nodeId);
			if (!node)
				continue;
			if (node->GetType() == VansAnimGraphNodeType::StateMachine)
			{
				const auto* definition = static_cast<const AnimGraphStateMachineNode*>(node);
				VansAnimGraphStateMachineRuntimeState& runtime = GetStateMachineState(nodeId, *definition);
				if (!stateName.empty() && stateName != runtime.currentStateName)
				{
					bool found = false;
					for (const AnimatorState& state : definition->m_States)
						if (state.name == stateName) { found = true; break; }
					if (!found)
						return false;
					runtime.currentStateName = stateName;
					runtime.currentStateElapsedTime = 0.0f;
					runtime.activeTransitions.clear();
				}
				float& current = runtime.stateTimes[runtime.currentStateName];
				runtime.previousStateTimes[runtime.currentStateName] = current;
				current = time;
				m_PreviousActiveNodes[nodeId] = true;
				return true;
			}
			if (node->GetType() == VansAnimGraphNodeType::Clip)
			{
				VansAnimGraphClipRuntimeState& runtime = GetClipState(nodeId);
				runtime.previousTime = runtime.currentTime;
				runtime.currentTime = time;
				runtime.startPositionPending = false;
				m_PreviousActiveNodes[nodeId] = true;
				return true;
			}
		}
		return false;
	}

	bool VansAnimGraphInstance::SynchronizePrimaryStateMachineFrom(
		const VansAnimGraphInstance& leader,
		const std::unordered_map<std::string, VansAnimationClip>& clips)
	{
		int leaderNodeId = -1;
		const AnimGraphStateMachineNode* leaderDefinition = nullptr;
		const VansAnimGraphStateMachineRuntimeState* leaderRuntime = nullptr;
		for (int nodeId : leader.m_ExecutionPlan)
		{
			const VansAnimGraphNode* node = leader.m_Definition.GetNode(nodeId);
			auto runtime = leader.m_StateMachineStates.find(nodeId);
			if (node && node->GetType() == VansAnimGraphNodeType::StateMachine
				&& runtime != leader.m_StateMachineStates.end())
			{
				leaderNodeId = nodeId;
				leaderDefinition = static_cast<const AnimGraphStateMachineNode*>(node);
				leaderRuntime = &runtime->second;
				break;
			}
		}
		if (leaderNodeId < 0 || !leaderDefinition || !leaderRuntime
			|| leaderRuntime->currentStateName.empty())
			return false;

		int followerNodeId = -1;
		const AnimGraphStateMachineNode* followerDefinition = nullptr;
		for (int nodeId : m_ExecutionPlan)
		{
			const VansAnimGraphNode* node = m_Definition.GetNode(nodeId);
			if (node && node->GetType() == VansAnimGraphNodeType::StateMachine)
			{
				followerNodeId = nodeId;
				followerDefinition = static_cast<const AnimGraphStateMachineNode*>(node);
				break;
			}
		}
		if (followerNodeId < 0 || !followerDefinition)
			return false;

		auto findState = [](const AnimGraphStateMachineNode& definition,
		                    const std::string& stateName) -> const AnimatorState*
		{
			for (const AnimatorState& state : definition.m_States)
				if (state.name == stateName)
					return &state;
			return nullptr;
		};
		const AnimatorState* leaderCurrent = findState(*leaderDefinition, leaderRuntime->currentStateName);
		const AnimatorState* followerCurrent = findState(*followerDefinition, leaderRuntime->currentStateName);
		if (!leaderCurrent || !followerCurrent)
			return false;
		for (const auto& active : leaderRuntime->activeTransitions)
			if (!findState(*followerDefinition, active.previousStateName) || !findState(*followerDefinition, active.nextStateName))
				return false;

		auto mapTime = [&clips](const AnimatorState& sourceState,
		                       const AnimatorState& targetState,
		                       float sourceTime) -> float
		{
			auto sourceClip = clips.find(sourceState.clipName);
			auto targetClip = clips.find(targetState.clipName);
			if (sourceClip == clips.end() || targetClip == clips.end())
				return targetState.startTime;
			const float sourceEnd = sourceState.endTime < 0.0f
				? sourceClip->second.duration : sourceState.endTime;
			const float targetEnd = targetState.endTime < 0.0f
				? targetClip->second.duration : targetState.endTime;
			const float sourceSpan = sourceEnd - sourceState.startTime;
			const float targetSpan = targetEnd - targetState.startTime;
			if (sourceSpan <= 0.0f || targetSpan <= 0.0f)
				return targetState.startTime;
			const float rawProgress = (sourceTime - sourceState.startTime) / sourceSpan;
			return targetState.startTime + rawProgress * targetSpan;
		};

		// 外部状态同步必须在首次图初始化之后提交，否则首帧会被默认状态覆盖。
		if (m_UsesStagedPlayback && !m_InitializedNodes.count(m_Definition.GetOutputNodeId()))
			InitializeSubgraph(m_Definition.GetOutputNodeId());
		VansAnimGraphStateMachineRuntimeState& followerRuntime =
			GetStateMachineState(followerNodeId, *followerDefinition);
		followerRuntime.currentStateName = leaderRuntime->currentStateName;
		followerRuntime.activeTransitions = leaderRuntime->activeTransitions;
		followerRuntime.inertialRequests = leaderRuntime->inertialRequests;
		followerRuntime.currentStateElapsedTime = leaderRuntime->currentStateElapsedTime;
		followerRuntime.firstUpdate = false;
		followerRuntime.stateTimes.clear();
		followerRuntime.previousStateTimes.clear();

		auto synchronizeTimes = [&](const AnimatorState& sourceState, const AnimatorState& targetState)
		{
			auto current = leaderRuntime->stateTimes.find(sourceState.name);
			auto previous = leaderRuntime->previousStateTimes.find(sourceState.name);
			const float currentTime = current != leaderRuntime->stateTimes.end()
				? current->second : sourceState.startTime;
			const float previousTime = previous != leaderRuntime->previousStateTimes.end()
				? previous->second : currentTime;
			followerRuntime.stateTimes[targetState.name] = mapTime(sourceState, targetState, currentTime);
			followerRuntime.previousStateTimes[targetState.name] = mapTime(sourceState, targetState, previousTime);
		};
		synchronizeTimes(*leaderCurrent, *followerCurrent);
		for (const auto& active : leaderRuntime->activeTransitions)
			for (const auto& name : {active.previousStateName, active.nextStateName})
				if (const auto* source = findState(*leaderDefinition, name))
					if (const auto* target = findState(*followerDefinition, name)) synchronizeTimes(*source, *target);
		m_PreviousActiveNodes[followerNodeId] = true;
		return true;
	}

	VansAnimGraphRuntimeStateSnapshot VansAnimGraphInstance::CaptureRuntimeState() const
	{
		VansAnimGraphRuntimeStateSnapshot snapshot;
		snapshot.clipStates = m_ClipStates;
		snapshot.stateMachineStates = m_StateMachineStates;
		snapshot.blendSpaceStates = m_BlendSpaceStates;
		snapshot.blendAlphaStates = m_BlendAlphaStates;
		snapshot.enumBlendStates = m_EnumBlendStates;
		snapshot.inertializationStates = m_InertializationStates;
		snapshot.activeNodes = m_PreviousActiveNodes;
		snapshot.initializedNodes = m_InitializedNodes;
		snapshot.updatedNodes = m_UpdatedNodes;
		snapshot.syncGroups = m_SyncGroups;
		snapshot.poseSnapshots = m_PoseSnapshots;
		snapshot.poseHistoryStates = m_PoseHistoryStates;
		return snapshot;
	}

	bool VansAnimGraphInstance::RestoreRuntimeState(
		const VansAnimGraphRuntimeStateSnapshot& snapshot)
	{
		bool fullyCompatible = true;
		m_BlendAlphaStates.clear();
		m_EnumBlendStates.clear();
		m_InertializationStates.clear();
		for (const auto& [id, state] : snapshot.enumBlendStates)
		{
			const auto* node = m_Definition.GetNode(id);
			if (!node || node->GetType() != VansAnimGraphNodeType::BlendListByEnum
				|| state.activeCase < 0 || !std::isfinite(state.elapsed)
				|| !std::isfinite(state.duration) || state.duration < 0.0f
				|| state.weights.size() != static_cast<const AnimGraphBlendListByEnumNode*>(node)->m_EnumValues.size() + 1
				|| static_cast<std::size_t>(state.activeCase) >= state.weights.size()
				|| state.startWeights.size() != state.weights.size()
				|| !std::all_of(state.weights.begin(), state.weights.end(), [](float weight)
					{ return std::isfinite(weight) && weight >= 0.0f; })
				|| !std::all_of(state.startWeights.begin(), state.startWeights.end(), [](float weight)
					{ return std::isfinite(weight) && weight >= 0.0f; }))
				fullyCompatible = false;
			else m_EnumBlendStates.emplace(id, state);
		}
		for (const auto& [id, state] : snapshot.inertializationStates)
			if (const auto* node = m_Definition.GetNode(id); node && node->GetType() == VansAnimGraphNodeType::Inertialization && state.IsFinite())
				m_InertializationStates.emplace(id, state);
			else fullyCompatible = false;
		for (const auto& [id, state] : snapshot.blendAlphaStates)
			if (const auto* node = m_Definition.GetNode(id); node && node->GetType() == VansAnimGraphNodeType::Blend && std::isfinite(state.value))
				m_BlendAlphaStates.emplace(id, state);
			else fullyCompatible = false;
		m_InitializedNodes.clear(); m_UpdatedNodes.clear(); m_InitializedThisFrame.clear();
		for (int id : snapshot.initializedNodes)
			if (m_Definition.GetNode(id)) m_InitializedNodes.insert(id); else fullyCompatible = false;
		for (int id : snapshot.updatedNodes)
			if (m_Definition.GetNode(id)) m_UpdatedNodes.insert(id); else fullyCompatible = false;
		m_ClipStates.clear();
		m_StateMachineStates.clear();
		m_BlendSpaceStates.clear();
		m_SyncGroups.clear();
		m_ExternalSyncGroups.clear();
		m_PoseSnapshots = snapshot.poseSnapshots;
		m_PoseHistoryStates.clear();
		for(const auto& [id,state]:snapshot.poseHistoryStates)
		{
			const auto* node=m_Definition.GetNode(id);
			if(!node || node->GetType()!=VansAnimGraphNodeType::PoseHistoryBlend){fullyCompatible=false;continue;}
			bool finite=true;
			for(const auto* pose:{&state.cached,&state.previous,&state.origin,&state.damped})for(const auto& bone:*pose)
				finite &= std::isfinite(bone.translation.x+bone.translation.y+bone.translation.z+bone.rotation.x+bone.rotation.y+bone.rotation.z+bone.rotation.w+bone.scale.x+bone.scale.y+bone.scale.z);
			for(int c=0;c<4;++c)for(int r=0;r<4;++r)finite &= std::isfinite(state.cachedWorld[c][r]) && std::isfinite(state.previousWorld[c][r]);
			if(finite)m_PoseHistoryStates.emplace(id,state);else fullyCompatible=false;
		}
		for (const auto& [name, group] : snapshot.syncGroups)
			if (m_Definition.GetNode(group.leaderNode) && std::isfinite(group.previousTime) && std::isfinite(group.currentTime))
				m_SyncGroups.emplace(name, group);
			else fullyCompatible = false;
		for (const auto& [id, state] : snapshot.blendSpaceStates)
		{
			const auto* node = m_Definition.GetNode(id);
			if (!node || node->GetType() != VansAnimGraphNodeType::BlendSpace2D) { fullyCompatible = false; continue; }
			const auto valid = [](const auto& filter)
			{
				return std::isfinite(filter.window) && filter.window >= 0 && std::isfinite(filter.time)
					&& std::isfinite(filter.output) && (filter.samples.empty() || filter.writeIndex < filter.samples.size())
					&& std::all_of(filter.samples.begin(), filter.samples.end(), [](const auto& sample)
					{ return std::isfinite(sample.value) && std::isfinite(sample.time); });
			};
			const auto* blend = static_cast<const AnimGraphBlendSpace2DNode*>(node);
			if (!valid(state.x) || !valid(state.y) || !std::isfinite(state.normalizedTime)
				|| state.normalizedTime < 0 || state.normalizedTime > 1 || state.markerLeader < -1
				|| state.markerLeader >= static_cast<int>(blend->m_Samples.size())
				|| std::any_of(state.activeSamples.begin(), state.activeSamples.end(), [&](int sample)
					{ return sample < 0 || sample >= static_cast<int>(blend->m_Samples.size()); }))
			{ fullyCompatible = false; continue; }
			m_BlendSpaceStates[id] = state;
		}
		for (int nodeId : m_ExecutionPlan)
		{
			m_EvaluationCache[nodeId] = {};
			m_EvaluatedNodes[nodeId] = false;
			m_EvaluatingNodes[nodeId] = false;
			const auto active = snapshot.activeNodes.find(nodeId);
			m_PreviousActiveNodes[nodeId] = active != snapshot.activeNodes.end() && active->second;
		}

		for (const auto& [nodeId, state] : snapshot.clipStates)
		{
			const VansAnimGraphNode* node = m_Definition.GetNode(nodeId);
			if (!node || node->GetType() != VansAnimGraphNodeType::Clip
				|| !std::isfinite(state.previousTime) || !std::isfinite(state.currentTime))
			{
				fullyCompatible = false;
				continue;
			}
			m_ClipStates.emplace(nodeId, state);
		}

		for (const auto& [nodeId, source] : snapshot.stateMachineStates)
		{
			const VansAnimGraphNode* node = m_Definition.GetNode(nodeId);
			if (!node || node->GetType() != VansAnimGraphNodeType::StateMachine)
			{
				fullyCompatible = false;
				continue;
			}
			const auto* definition = static_cast<const AnimGraphStateMachineNode*>(node);
			std::unordered_set<std::string> stateNames;
			for (const AnimatorState& state : definition->m_States)
				stateNames.insert(state.name);
			if (stateNames.find(source.currentStateName) == stateNames.end())
			{
				fullyCompatible = false;
				continue;
			}

			VansAnimGraphStateMachineRuntimeState restored = source;
			bool validTransitions = true;
			for (const auto& active : restored.activeTransitions)
			{
				if (!stateNames.count(active.previousStateName) || !stateNames.count(active.nextStateName)
					|| !std::isfinite(active.elapsedTime) || active.elapsedTime < 0
					|| !std::isfinite(active.duration) || active.duration < 0
					|| !std::isfinite(active.alpha) || active.alpha < 0 || active.alpha > 1) validTransitions = false;
			}
			if (!validTransitions) { restored.activeTransitions.clear(); fullyCompatible = false; }
			auto retainValidTimes = [&](std::unordered_map<std::string, float>& times)
			{
				for (auto it = times.begin(); it != times.end();)
				{
					if (stateNames.find(it->first) == stateNames.end() || !std::isfinite(it->second))
					{
						fullyCompatible = false;
						it = times.erase(it);
					}
					else ++it;
				}
			};
			retainValidTimes(restored.stateTimes);
			retainValidTimes(restored.previousStateTimes);
			retainValidTimes(restored.relevantClipRemaining);
			for (const AnimatorState& state : definition->m_States)
			{
				restored.stateTimes.try_emplace(state.name, state.startTime);
				restored.previousStateTimes.try_emplace(state.name, state.startTime);
			}
			m_StateMachineStates.emplace(nodeId, std::move(restored));
		}
		return fullyCompatible;
	}

	VansAnimGraphClipRuntimeState& VansAnimGraphInstance::GetClipState(int nodeId)
	{
		auto [it, inserted] = m_ClipStates.try_emplace(nodeId);
		if (inserted)
		{
			const auto* node = m_Definition.GetNode(nodeId);
			if (node && node->GetType() == VansAnimGraphNodeType::Clip)
			{
				it->second.previousTime = it->second.currentTime = static_cast<const AnimGraphClipNode*>(node)->m_StartPosition;
				it->second.startPositionPending = true;
			}
		}
		return it->second;
	}

	VansAnimGraphStateMachineRuntimeState& VansAnimGraphInstance::GetStateMachineState(
		int nodeId, const AnimGraphStateMachineNode& definition)
	{
		auto [it, inserted] = m_StateMachineStates.try_emplace(nodeId);
		if (inserted)
		{
			it->second.currentStateName = definition.m_DefaultStateName;
			for (const AnimatorState& state : definition.m_States)
			{
				it->second.stateTimes[state.name] = state.startTime;
				it->second.previousStateTimes[state.name] = state.startTime;
			}
		}
		return it->second;
	}

}
