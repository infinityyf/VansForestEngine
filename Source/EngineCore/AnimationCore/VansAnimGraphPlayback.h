#pragma once

#include "VansAnimGraph.h"

#include <algorithm>
#include <cmath>

namespace VansGraphics::AnimGraphDetail
{
	inline AnimGraphPose PlaybackPlaceholder() { AnimGraphPose pose; pose.valid = true; return pose; }

	inline bool RequiresStagedPlayback(const VansAnimGraphNode& node)
	{
		if (node.GetType() == VansAnimGraphNodeType::BlendListByEnum) return true;
		if (node.GetType() == VansAnimGraphNodeType::Inertialization) return true;
		if (node.GetType() == VansAnimGraphNodeType::Clip) return !static_cast<const AnimGraphClipNode&>(node).m_SyncGroup.empty();
		if (node.GetType() == VansAnimGraphNodeType::Blend) return static_cast<const AnimGraphBlendNode&>(node).m_InterpolateAlpha;
		if (node.GetType() == VansAnimGraphNodeType::BlendSpace2D) return !static_cast<const AnimGraphBlendSpace2DNode&>(node).m_SyncGroup.empty();
		if (node.GetType() == VansAnimGraphNodeType::StateMachine)
		{
			const auto& machine = static_cast<const AnimGraphStateMachineNode&>(node);
			return std::any_of(machine.m_States.begin(), machine.m_States.end(), [](const auto& state){return state.conduit;})
				|| machine.m_MaxTransitionsPerFrame > 1 || machine.m_SkipFirstUpdateTransition
				|| std::any_of(machine.m_States.begin(),machine.m_States.end(),[](const auto& s){return s.alwaysResetOnEntry;})
				|| std::any_of(machine.m_Transitions.begin(),machine.m_Transitions.end(),[](const auto& t){return t.requireRelevantClipFinished || t.automaticRemainingTime || t.inertialization
					|| std::any_of(t.conditions.begin(),t.conditions.end(),[](const auto& c){return c.source!=AnimatorConditionSource::Parameter;});});
		}
		return false;
	}

	// 映射完整循环区间，保留跨零点、多圈与反向事件。
	inline bool MapLoopMarkerTime(const VansAnimationClip& source, const VansAnimationClip& target,
		float rawTime, float& mapped)
	{
		if (source.duration <= 0 || target.duration <= 0 || source.syncMarkers.empty()
			|| source.syncMarkers.size() != target.syncMarkers.size()) return false;
		VansAnimationFrameVector<const AnimationSyncMarker*> a, b;
		for (const auto& marker : source.syncMarkers) a.push_back(&marker);
		for (const auto& marker : target.syncMarkers) b.push_back(&marker);
		const auto less = [](const auto* x, const auto* y) { return x->time < y->time; };
		std::stable_sort(a.begin(), a.end(), less); std::stable_sort(b.begin(), b.end(), less);
		const auto id = [](const auto* marker) { return marker->id ? marker->id : VansAnimationStableId(marker->name); };
		const size_t count = a.size();
		for (size_t i = 0; i < count; ++i)
			if (!std::isfinite(a[i]->time) || a[i]->time < 0 || a[i]->time >= source.duration
				|| !std::isfinite(b[i]->time) || b[i]->time < 0 || b[i]->time >= target.duration
				|| (i && (a[i]->time <= a[i-1]->time || b[i]->time <= b[i-1]->time))) return false;
		size_t offset = count;
		for (size_t j = 0; j < count; ++j)
		{
			bool matches = true;
			for (size_t i = 0; i < count; ++i) matches = matches && id(a[i]) == id(b[(j+i)%count]);
			if (matches) { offset = j; break; }
		}
		if (offset == count) return false;
		const float cycle = std::floor((rawTime - a[0]->time) / source.duration);
		const float local = rawTime - cycle * source.duration;
		size_t index = 0;
		while (index + 1 < count && a[index+1]->time <= local) ++index;
		const float end = index + 1 < count ? a[index+1]->time : a[0]->time + source.duration;
		const size_t targetIndex = (offset + index) % count;
		const float targetStart = b[targetIndex]->time + (offset + index >= count ? target.duration : 0);
		const float targetRange = (targetIndex + 1 < count ? b[targetIndex+1]->time
			: b[0]->time + target.duration) - b[targetIndex]->time;
		mapped = cycle * target.duration + targetStart + (local-a[index]->time)/(end-a[index]->time)*targetRange;
		return true;
	}
}
