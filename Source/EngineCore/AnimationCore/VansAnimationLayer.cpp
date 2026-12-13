#include "VansAnimationLayer.h"

#include "VansPoseMath.h"
#include "../Util/VansLog.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace VansGraphics
{
	namespace
	{
		std::string_view NodeTransformKey(const SampledNodeTransform& transform)
		{
			return !transform.nodePath.empty() ? transform.nodePath : transform.nodeName;
		}

		VansAnimationFrameVector<SampledNodeTransform> BlendNodeTransforms(
			const VansAnimationFrameVector<SampledNodeTransform>& first,
			const VansAnimationFrameVector<SampledNodeTransform>& second,
			float alpha)
		{
			if (first.empty()) return second;
			if (second.empty()) return first;
			VansAnimationFrameVector<bool> consumed(second.size(), false);
			VansAnimationFrameVector<SampledNodeTransform> result;
			result.reserve(std::max(first.size(), second.size()));
			for (const SampledNodeTransform& transform : first)
			{
				std::size_t found = second.size();
				for (std::size_t index = 0; index < second.size(); ++index)
					if (!consumed[index] && NodeTransformKey(second[index]) == NodeTransformKey(transform))
					{ found = index; break; }
				if (found == second.size())
				{
					result.push_back(transform);
					continue;
				}
				SampledNodeTransform blended = transform;
				blended.modelTransform = VansPoseMath::BlendTransforms(
					transform.modelTransform, second[found].modelTransform, alpha);
				result.push_back(std::move(blended));
				consumed[found] = true;
			}
			for (std::size_t index = 0; index < second.size(); ++index)
				if (!consumed[index]) result.push_back(second[index]);
			return result;
		}

		bool SameEventOccurrence(const VansAnimationEventSample& first,
		                         const VansAnimationEventSample& second)
		{
			return first.id == second.id && first.clipId == second.clipId
				&& first.sourceNodeId == second.sourceNodeId
				&& first.sourceLayerId == second.sourceLayerId
				&& first.loopIndex == second.loopIndex
				&& std::abs(first.sourceTime - second.sourceTime) <= 1.0e-6f;
		}

		void AppendWeightedEvents(VansAnimationFrameVector<VansAnimationEventSample>& destination,
		                          const VansAnimationFrameVector<VansAnimationEventSample>& source,
		                          float weight)
		{
			if (weight <= 0.0f)
				return;
			for (const VansAnimationEventSample& event : source)
			{
				VansAnimationEventSample weighted = event;
				weighted.weight *= weight;
				auto duplicate = std::find_if(destination.begin(), destination.end(),
					[&](const VansAnimationEventSample& existing)
					{
						return SameEventOccurrence(existing, weighted);
					});
				if (duplicate == destination.end())
					destination.push_back(std::move(weighted));
				else
					duplicate->weight = std::clamp(duplicate->weight + weighted.weight, 0.0f, 1.0f);
			}
		}

		VansRootMotionDelta BlendRootMotion(const VansRootMotionDelta& first,
		                                         const VansRootMotionDelta& second,
		                                         float alpha)
		{
			if (!first.valid) return second;
			if (!second.valid) return first;
			const VansBoneTransform blended = VansPoseMath::BlendTransforms(
				{ first.translation, first.rotation, first.scale },
				{ second.translation, second.rotation, second.scale }, alpha);
			return { blended.translation, blended.rotation, blended.scale, true };
		}

		VansAnimationFrameVector<VansAnimationCurveSample> BlendCurves(
			const VansAnimationFrameVector<VansAnimationCurveSample>& first,
			const VansAnimationFrameVector<VansAnimationCurveSample>& second,
			float alpha, bool preserveMissing)
		{
			if (!preserveMissing && alpha <= 1.0e-5f) return first;
			if (!preserveMissing && std::abs(alpha - 1.0f) <= 1.0e-5f) return second;
			VansAnimationFrameVector<bool> consumed(second.size(), false);
			VansAnimationFrameVector<VansAnimationCurveSample> result;
			result.reserve(first.size() + second.size());
			for (const VansAnimationCurveSample& curve : first)
			{
				if (!curve.present)
					continue;
				std::size_t found = second.size();
				for (std::size_t index = 0; index < second.size(); ++index)
					if (!consumed[index] && second[index].present && second[index].id == curve.id)
					{ found = index; break; }
				if (found == second.size())
				{
					result.push_back(curve);
					if (!preserveMissing) result.back().value *= 1.0f - alpha;
					continue;
				}
				VansAnimationCurveSample blended = curve;
				blended.value = glm::mix(curve.value, second[found].value, alpha);
				result.push_back(std::move(blended));
				consumed[found] = true;
			}
			for (std::size_t index = 0; index < second.size(); ++index)
				if (!consumed[index] && second[index].present)
				{ result.push_back(second[index]); if (!preserveMissing) result.back().value *= alpha; }
			return result;
		}

		VansAnimationSyncState BlendSync(const VansAnimationSyncState& first,
		                                 const VansAnimationSyncState& second,
		                                 float alpha)
		{
			if (!first.valid) return second;
			if (!second.valid) return first;
			if (first.groupId == second.groupId && first.markerId == second.markerId
			    && first.nextMarkerId == second.nextMarkerId)
			{
				VansAnimationSyncState result = first;
				result.normalizedTime = glm::mix(first.normalizedTime, second.normalizedTime, alpha);
				result.phase = glm::mix(first.phase, second.phase, alpha);
				return result;
			}
			return alpha < 0.5f ? first : second;
		}
	}

	VansPosePayload VansAnimationLayerMixer::BlendWeighted(
		const VansAnimationFrameVector<VansPosePayload>& poses,
		const VansAnimationFrameVector<float>& weights)
	{
		VansPosePayload result;
		if (poses.empty() || poses.size() != weights.size()) return result;
		const size_t boneCount = poses.front().localPose.size();
		for (const auto& pose : poses)
			if (!pose.valid || pose.localPose.size() != boneCount) return result;
		result.localPose.resize(boneCount);
		for (auto& bone : result.localPose)
			bone = { glm::vec3(0.0f), glm::quat(0.0f, 0.0f, 0.0f, 0.0f), glm::vec3(0.0f) };
		result.rootMotion.rotation = glm::quat(0.0f, 0.0f, 0.0f, 0.0f);
		result.rootMotion.scale = glm::vec3(0.0f);
		result.sourceWeight = 0.0f;
		size_t dominant = 0;
		for (size_t i = 0; i < poses.size(); ++i)
		{
			const auto& pose = poses[i];
			const float weight = weights[i];
			if (!std::isfinite(weight) || weight < 0.0f) return {};
			if (weight <= 0.0f) continue;
			if (weight > weights[dominant]) dominant = i;
			for (size_t boneIndex = 0; boneIndex < boneCount; ++boneIndex)
			{
				auto& target = result.localPose[boneIndex];
				const auto& source = pose.localPose[boneIndex];
				target.translation += source.translation * weight;
				target.scale += source.scale * weight;
				// Match shortest-hemisphere accumulation against the partial sum.
				target.rotation += source.rotation * (glm::dot(target.rotation, source.rotation) < 0.0f ? -weight : weight);
			}
			const auto& root = pose.rootMotion;
			const glm::quat rootRotation = root.valid ? root.rotation : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
			result.rootMotion.translation += (root.valid ? root.translation : glm::vec3(0.0f)) * weight;
			result.rootMotion.scale += (root.valid ? root.scale : glm::vec3(1.0f)) * weight;
			result.rootMotion.rotation += rootRotation * (glm::dot(result.rootMotion.rotation, rootRotation) < 0.0f ? -weight : weight);
			result.rootMotion.valid |= root.valid;
			for (const auto& curve : pose.curves)
			{
				if (!curve.present) continue;
				auto found = std::find_if(result.curves.begin(), result.curves.end(),
					[&](const auto& candidate) { return candidate.id == curve.id; });
				if (found == result.curves.end())
				{
					result.curves.push_back(curve);
					result.curves.back().value *= weight;
				}
				else found->value += curve.value * weight;
			}
			AppendWeightedEvents(result.events, pose.events, weight);
			result.sourceWeight += pose.sourceWeight * weight;
		}
		for (auto& bone : result.localPose)
			bone.rotation = glm::dot(bone.rotation, bone.rotation) > 1.0e-12f
				? glm::normalize(bone.rotation) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		result.rootMotion.rotation = glm::dot(result.rootMotion.rotation, result.rootMotion.rotation) > 1.0e-12f
			? glm::normalize(result.rootMotion.rotation) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		result.sync = poses[dominant].sync;
		result.sourceAdditive = poses[dominant].sourceAdditive;
		result.sourceBoneMask = poses[dominant].sourceBoneMask;
		// Scene tracks blend only over sources containing that track. Accumulate
		// quaternion components once, just as for skeleton bones above.
		VansAnimationFrameVector<float> nodeWeights;
		VansAnimationFrameVector<VansBoneTransform> nodeTransforms;
		float accumulated = 0.0f;
		for (size_t i = 0; i < poses.size(); ++i)
		{
			if (weights[i] <= 0.0f) continue;
			for (const auto& source : poses[i].nodeTransforms)
			{
				VansBoneTransform sourceTransform;
				if (!VansPoseMath::TryDecompose(source.modelTransform, sourceTransform)) return {};
				auto found = std::find_if(result.nodeTransforms.begin(), result.nodeTransforms.end(),
					[&](const auto& candidate) { return NodeTransformKey(candidate) == NodeTransformKey(source); });
				if (found == result.nodeTransforms.end())
				{
					result.nodeTransforms.push_back(source);
					found = result.nodeTransforms.end() - 1;
					nodeTransforms.push_back({ glm::vec3(0), glm::quat(0, 0, 0, 0), glm::vec3(0) });
					nodeWeights.push_back(0.0f);
				}
				auto& target = nodeTransforms[found - result.nodeTransforms.begin()];
				target.translation += sourceTransform.translation * weights[i];
				target.scale += sourceTransform.scale * weights[i];
				target.rotation += sourceTransform.rotation *
					(glm::dot(target.rotation, sourceTransform.rotation) < 0 ? -weights[i] : weights[i]);
				nodeWeights[found - result.nodeTransforms.begin()] += weights[i];
			}
			accumulated += weights[i];
		}
		for (size_t i = 0; i < result.nodeTransforms.size(); ++i)
		{
			auto& target = nodeTransforms[i];
			target.translation /= nodeWeights[i];
			target.scale /= nodeWeights[i];
			target.rotation = glm::dot(target.rotation, target.rotation) > 1.0e-12f
				? glm::normalize(target.rotation) : glm::quat(1, 0, 0, 0);
			result.nodeTransforms[i].modelTransform = VansPoseMath::Compose(target);
		}
		result.valid = accumulated > 0.0f;
		return result;
	}

	VansPosePayload VansAnimationLayerMixer::BlendOverride(const VansPosePayload& first,
	                                                   const VansPosePayload& second,
	                                                   float alpha)
	{
		if (!first.valid) return second;
		if (!second.valid) return first;
		const float weight = std::clamp(alpha, 0.0f, 1.0f);
		VansPosePayload result;
		VansPoseMath::BlendPoses(first.localPose, second.localPose, weight, result.localPose);
		result.rootMotion = BlendRootMotion(first.rootMotion, second.rootMotion, weight);
		// 普通有效姿态混合保留单侧曲线；按零参与的线性曲线混合由独立入口提供。
		result.curves = BlendCurves(first.curves, second.curves, weight, true);
		AppendWeightedEvents(result.events, first.events, 1.0f - weight);
		AppendWeightedEvents(result.events, second.events, weight);
		result.nodeTransforms = BlendNodeTransforms(first.nodeTransforms, second.nodeTransforms, weight);
		result.sync = BlendSync(first.sync, second.sync, weight);
		// 程序化命令属于唯一 Target Procedural Graph，不允许跨 Pose Layer 混合。
		result.proceduralNodeIds = weight < 0.5f
			? first.proceduralNodeIds : second.proceduralNodeIds;
		result.sourceWeight = glm::mix(first.sourceWeight, second.sourceWeight, weight);
		result.valid = true;
		return result;
	}

	VansPosePayload VansAnimationLayerMixer::ApplyAdditive(const VansPosePayload& base,
	                                                    const VansPosePayload& additive,
	                                                    float weight)
	{
		if (!base.valid || !additive.valid)
			return base;
		const float clampedWeight = std::clamp(weight, 0.0f, 1.0f);
		VansPosePayload result = base;
		VansPoseMath::ApplyAdditivePose(base.localPose, additive.localPose,
		                                clampedWeight, result.localPose);
		for (const VansAnimationCurveSample& curve : additive.curves)
		{
			if (!curve.present)
				continue;
			auto found = std::find_if(result.curves.begin(), result.curves.end(),
				[&](const VansAnimationCurveSample& candidate)
				{ return candidate.present && candidate.id == curve.id; });
			if (found == result.curves.end())
			{
				VansAnimationCurveSample added = curve;
				added.value *= clampedWeight;
				result.curves.push_back(std::move(added));
			}
			else
				found->value += curve.value * clampedWeight;
		}
		AppendWeightedEvents(result.events, additive.events, clampedWeight);
		result.valid = true;
		return result;
	}

	namespace
	{
		constexpr float kLayerEpsilon = 1.0e-6f;
		constexpr float kLinearPoseWeightEpsilon = 1.0e-5f;

		VansBoneTransform ApplyRelativeAdditive(const VansBoneTransform& base,
		                                          const VansBoneTransform& source,
		                                          const VansBoneTransform& reference,
		                                          float weight, bool linearRotationBlend = false)
		{
			VansBoneTransform delta;
			delta.translation = source.translation - reference.translation;
			delta.rotation = glm::normalize(linearRotationBlend
				? source.rotation * glm::inverse(reference.rotation)
				: glm::inverse(reference.rotation) * source.rotation);
			delta.scale = glm::vec3(1.0f);
			for (int axis = 0; axis < 3; ++axis)
			{
				const float divisor = reference.scale[axis];
				const float tolerance=linearRotationBlend ? 1.e-8f : 1.e-6f;
				delta.scale[axis] = std::abs(divisor) > tolerance
					? source.scale[axis] / divisor : (linearRotationBlend ? 0.f : 1.f);
			}
			if (!linearRotationBlend) return VansPoseMath::ApplyAdditiveTransform(base, delta, weight);
			const float sign=delta.rotation.w>=0 ? 1.f : -1.f;
			VansBoneTransform result;
			result.translation = base.translation + delta.translation * weight;
			result.scale = base.scale * glm::mix(glm::vec3(1), delta.scale, weight);
			result.rotation = glm::normalize((glm::quat(1,0,0,0)*(sign*(1-weight))+delta.rotation*weight)*base.rotation);
			return result;
		}


        glm::vec3 Channels(const VansCompiledBoneMask& mask,size_t index)
        {return mask.channelWeights.empty()?glm::vec3(1):mask.channelWeights[index];}
        void MixLocalChannels(VansBoneTransform& mixed,const VansBoneTransform& base,
            const VansBoneTransform& source,const VansBoneTransform& reference,
            const VansAnimationLayerDefinition& definition,float weight,glm::vec3 channels)
        {
            if(definition.blendMode==VansLayerBlendMode::Override)
            {
                mixed.translation=glm::mix(base.translation,source.translation,weight*channels.x);
                mixed.scale=glm::mix(base.scale,source.scale,weight*channels.z);
            }
            else
            {
                mixed.translation=ApplyRelativeAdditive(base,source,reference,weight*channels.x,definition.linearRotationBlend).translation;
                mixed.scale=ApplyRelativeAdditive(base,source,reference,weight*channels.z,definition.linearRotationBlend).scale;
            }
        }
		void ApplyLocalBoneMix(VansAnimationFrameVector<VansBoneTransform>& result,
		                       const VansPosePayload& layer,
		                       const VansAnimationLayerDefinition& definition,
		                       const VansCompiledBoneMask& mask,
		                       const VansAnimationFrameVector<VansBoneTransform>& reference,
		                       float weight)
		{
			for (size_t index = 0; index < result.size(); ++index)
			{
				const auto original=result[index];
                const auto channels=Channels(mask,index);
                const float totalWeight=std::clamp(weight*mask.weights[index],0.0f,1.0f);
                float boneWeight=totalWeight*channels.y;
				if(totalWeight<=(definition.linearRotationBlend ? kLinearPoseWeightEpsilon : kLayerEpsilon))continue;
				if (definition.linearRotationBlend && definition.blendMode==VansLayerBlendMode::Override && boneWeight>=1-kLinearPoseWeightEpsilon)
					boneWeight=1;
				if (definition.blendMode == VansLayerBlendMode::Override && definition.linearRotationBlend)
				{
					const auto& source=layer.localPose[index];auto& target=result[index];
					const float sign=glm::dot(target.rotation,source.rotation)<0 ? -1.f : 1.f;
					target.translation=glm::mix(target.translation,source.translation,boneWeight);
					target.scale=glm::mix(target.scale,source.scale,boneWeight);
					target.rotation=glm::normalize(target.rotation*(sign*(1-boneWeight))+source.rotation*boneWeight);
				}
				else if (definition.blendMode == VansLayerBlendMode::Override)
					result[index] = VansPoseMath::BlendTransforms(result[index], layer.localPose[index], boneWeight);
				else
					result[index] = ApplyRelativeAdditive(result[index], layer.localPose[index],
					                                      reference[index], boneWeight,definition.linearRotationBlend);
                if(channels!=glm::vec3(1))MixLocalChannels(result[index],original,layer.localPose[index],reference[index],definition,totalWeight,channels);
			}
		}

		void ApplyMeshSpaceMix(VansAnimationFrameVector<VansBoneTransform>& result,
		                          const VansPosePayload& layer,
		                          const VansAnimationLayerDefinition& definition,
		                          const VansCompiledBoneMask& mask,
		                          const Skeleton& skeleton,
		                          const VansAnimationFrameVector<VansBoneTransform>& reference,
		                          float weight)
		{
			// UE's mesh-space-rotation flag changes only the rotation blend. Translation
			// and scale remain local; blending complete component-space matrices moves
			// children when their parents rotate and also introduces scale/shear drift.
			VansAnimationFrameVector<glm::quat> baseRotation(result.size());
			VansAnimationFrameVector<glm::quat> layerRotation(result.size());
			VansAnimationFrameVector<glm::quat> referenceRotation(result.size());
			VansAnimationFrameVector<glm::quat> blendedRotation(result.size());
			if (!skeleton.ValidateTopology())
				return;
			for (int boneIndex : skeleton.topologicalOrder)
			{
				const std::size_t index = static_cast<std::size_t>(boneIndex);
				const int parent = skeleton.bones[index].parentIndex;
				const glm::quat parentBase = parent < 0 ? glm::quat(1, 0, 0, 0) : baseRotation[parent];
				const glm::quat parentLayer = parent < 0 ? glm::quat(1, 0, 0, 0) : layerRotation[parent];
				const glm::quat parentReference = parent < 0 ? glm::quat(1, 0, 0, 0) : referenceRotation[parent];
				baseRotation[index] = glm::normalize(parentBase * result[index].rotation);
				layerRotation[index] = glm::normalize(parentLayer * layer.localPose[index].rotation);
				referenceRotation[index] = glm::normalize(parentReference * reference[index].rotation);
			}
			for (int boneIndex : skeleton.topologicalOrder)
			{
				const std::size_t index = static_cast<std::size_t>(boneIndex);
				const int parent = skeleton.bones[index].parentIndex;
				const auto original=result[index];
                const auto channels=Channels(mask,index);
                const float totalWeight=std::clamp(weight*mask.weights[index],0.0f,1.0f);
                float boneWeight=totalWeight*channels.y;
				if (definition.linearRotationBlend && boneWeight<=kLinearPoseWeightEpsilon) boneWeight=0;
				if (definition.linearRotationBlend && definition.blendMode==VansLayerBlendMode::Override && boneWeight>=1-kLinearPoseWeightEpsilon)
					boneWeight=1;
				VansBoneTransform mixed = result[index];
				glm::quat meshRotation = baseRotation[index];
				if (boneWeight > (definition.linearRotationBlend ? kLinearPoseWeightEpsilon : kLayerEpsilon))
				{
					if (definition.blendMode == VansLayerBlendMode::Override)
					{
						mixed.translation = glm::mix(mixed.translation, layer.localPose[index].translation, boneWeight);
						mixed.scale = glm::mix(mixed.scale, layer.localPose[index].scale, boneWeight);
						if (definition.linearRotationBlend && boneWeight == 1.0f)
							meshRotation = layerRotation[index];
						else
					{
							const float sign = glm::dot(meshRotation, layerRotation[index]) < 0.0f ? -1.0f : 1.0f;
							meshRotation = definition.linearRotationBlend
								? glm::normalize(meshRotation * (sign * (1.0f - boneWeight))
									+ layerRotation[index] * boneWeight)
								: glm::normalize(meshRotation * (1.0f - boneWeight)
									+ layerRotation[index] * (sign * boneWeight));
						}
					}
					else
					{
						mixed = ApplyRelativeAdditive(mixed, layer.localPose[index], reference[index], boneWeight,definition.linearRotationBlend);
						glm::quat delta = glm::normalize(layerRotation[index] * glm::inverse(referenceRotation[index]));
						const float sign = definition.linearRotationBlend && delta.w < 0.0f ? -1.0f : 1.0f;
						if (!definition.linearRotationBlend && delta.w < 0.0f) delta = -delta;
						meshRotation = glm::normalize((glm::quat(1, 0, 0, 0) * (sign * (1.0f - boneWeight))
							+ delta * boneWeight)
							* baseRotation[index]);
					}
				}
				blendedRotation[index] = meshRotation;
				mixed.rotation = glm::normalize(
					(parent < 0 ? glm::quat(1, 0, 0, 0) : glm::inverse(blendedRotation[parent]))
					* meshRotation);
				if(channels!=glm::vec3(1))MixLocalChannels(mixed,original,layer.localPose[index],reference[index],definition,totalWeight,channels);
				result[index] = mixed;
			}
		}

		void ApplyCurves(VansPosePayload& result, const VansPosePayload& layer,
		                 VansLayerCurveMode mode, float weight, const VansCompiledBoneMask& mask)
		{
			if (mode == VansLayerCurveMode::BaseOnly || weight <= kLinearPoseWeightEpsilon)
				return;
			if (mode == VansLayerCurveMode::Blend)
			{
				result.curves = BlendCurves(result.curves, layer.curves, weight, false);
				return;
			}
			float curveWeight = 0.0f;
			for (float boneMask : mask.weights)
				curveWeight = std::max(curveWeight, std::clamp(weight * boneMask, 0.0f, 1.0f));
			if (curveWeight <= kLinearPoseWeightEpsilon) curveWeight = 0.0f;
			if ((mode == VansLayerCurveMode::Accumulate || mode == VansLayerCurveMode::Normalize) && curveWeight == 0.0f)
				return;
			const float normalization = mode == VansLayerCurveMode::Normalize ? 1.0f / (1.0f + curveWeight) : 1.0f;
			if (mode == VansLayerCurveMode::Normalize)
				for (auto& curve : result.curves)
					if (curve.present) curve.value *= normalization;
			for (const VansAnimationCurveSample& curve : layer.curves)
			{
				if (!curve.present)
					continue;
				auto found = std::find_if(result.curves.begin(), result.curves.end(),
					[&](const VansAnimationCurveSample& candidate)
					{ return candidate.present && candidate.id == curve.id; });
				if (found == result.curves.end())
				{
					result.curves.push_back(curve);
					if (mode == VansLayerCurveMode::Accumulate || mode == VansLayerCurveMode::Normalize)
						result.curves.back().value *= curveWeight * normalization;
					continue;
				}
				float& value = found->value;
				switch (mode)
				{
				case VansLayerCurveMode::BaseOnly: break;
				case VansLayerCurveMode::Override: value = curve.value; break;
				case VansLayerCurveMode::Blend: break;
				case VansLayerCurveMode::Normalize:
				case VansLayerCurveMode::Accumulate: value += curve.value * (curveWeight * normalization); break;
				case VansLayerCurveMode::Min: value = std::min(value, curve.value); break;
				case VansLayerCurveMode::Max: value = std::max(value, curve.value); break;
				}
			}
		}

		VansRootMotionDelta BlendRoot(const VansRootMotionDelta& base,
		                              const VansRootMotionDelta& layer, float weight)
		{
			if (!base.valid) return layer;
			if (!layer.valid) return base;
			const VansBoneTransform transform = VansPoseMath::BlendTransforms(
				{ base.translation, base.rotation, base.scale },
				{ layer.translation, layer.rotation, layer.scale }, weight);
			VansRootMotionDelta result = weight < 0.5f ? base : layer;
			result.translation = transform.translation;
			result.rotation = transform.rotation;
			result.scale = transform.scale;
			result.valid = true;
			return result;
		}
	}

	const char* VansLayerCurveModeName(VansLayerCurveMode mode)
	{
		switch (mode)
		{
		case VansLayerCurveMode::BaseOnly: return "baseOnly";
		case VansLayerCurveMode::Override: return "override";
		case VansLayerCurveMode::Blend: return "blend";
		case VansLayerCurveMode::Normalize: return "normalize";
		case VansLayerCurveMode::Min: return "min";
		case VansLayerCurveMode::Max: return "max";
		case VansLayerCurveMode::Accumulate: return "accumulate";
		}
		return "";
	}

	bool VansParseLayerCurveMode(const std::string& name, VansLayerCurveMode& mode)
	{
		for (int value = static_cast<int>(VansLayerCurveMode::BaseOnly);
			value <= static_cast<int>(VansLayerCurveMode::Accumulate); ++value)
			if (name == VansLayerCurveModeName(static_cast<VansLayerCurveMode>(value)))
			{ mode = static_cast<VansLayerCurveMode>(value); return true; }
		return false;
	}

	void VansAnimationLayerMixer::BuildBindPose(const Skeleton& skeleton,
	                                           VansAnimationFrameVector<VansBoneTransform>& outPose)
	{
		outPose.resize(skeleton.bones.size());
		for (size_t index = 0; index < skeleton.bones.size(); ++index)
			VansPoseMath::TryDecompose(skeleton.bones[index].localTransform, outPose[index]);
	}

	VansPosePayload VansAnimationLayerMixer::ApplyLayer(
		VansPosePayload result,
		const VansPosePayload& layer,
		const VansAnimationLayerDefinition& definition,
		const VansCompiledBoneMask& mask,
		const Skeleton& skeleton,
		const VansAnimationFrameVector<VansBoneTransform>& referencePose,
		float layerWeight)
	{
		if (!result.valid || !layer.valid)
			return result;
		const float weight = std::clamp(layerWeight * layer.sourceWeight, 0.0f, 1.0f);
		if (result.localPose.size() != layer.localPose.size()
		    || result.localPose.size() != mask.weights.size()
		    || result.localPose.size() != referencePose.size()
		    || result.localPose.size() != skeleton.bones.size())
			return result;

		VansPosePayload adjustedLayer;
		if (definition.dynamicAdditive && definition.dynamicAdditiveWeight > kLayerEpsilon)
				adjustedLayer = ApplyDynamicAdditive(result, layer, referencePose, skeleton, mask,
					std::clamp(definition.dynamicAdditiveWeight, 0.0f, 1.0f), definition.rotationSpace,definition.linearRotationBlend);
		const auto& source = adjustedLayer.valid ? adjustedLayer : layer;
		if (definition.nodeTracks == VansLayerNodeTrackMode::Override && weight > kLayerEpsilon)
			result.nodeTransforms = BlendNodeTransforms(result.nodeTransforms, layer.nodeTransforms, weight);
		if (!mask.allZero && weight > kLayerEpsilon)
		{
			if (definition.rotationSpace == VansRotationBlendSpace::Mesh)
				ApplyMeshSpaceMix(result.localPose, source, definition, mask, skeleton, referencePose, weight);
			else
				ApplyLocalBoneMix(result.localPose, source, definition, mask, referencePose, weight);
		}

		ApplyCurves(result, layer, definition.curves, weight, mask);
		if (definition.events == VansLayerEventMode::Always
		    || (definition.events == VansLayerEventMode::ActiveOnly
		        && weight >= definition.eventWeightThreshold))
		{
			const std::uint64_t layerId = VansAnimationStableId(definition.id);
			for (VansAnimationEventSample event : layer.events)
			{
				event.sourceLayerId = layerId;
				event.weight *= weight;
				result.events.push_back(std::move(event));
			}
		}

		switch (definition.rootMotion)
		{
		case VansLayerRootMotionMode::Ignore:
		case VansLayerRootMotionMode::Base:
			break;
		case VansLayerRootMotionMode::BlendByRootWeight:
			result.rootMotion = BlendRoot(result.rootMotion, layer.rootMotion,
				std::clamp(weight * mask.rootWeight, 0.0f, 1.0f));
			break;
		case VansLayerRootMotionMode::Override:
			if (layer.rootMotion.valid && weight >= definition.eventWeightThreshold)
				result.rootMotion = layer.rootMotion;
			break;
		}
		if (result.rootMotion.valid && result.rootMotion.sourceLayerId == 0
		    && definition.rootMotion != VansLayerRootMotionMode::Ignore)
			result.rootMotion.sourceLayerId = VansAnimationStableId(definition.id);

		if (layer.sync.valid && weight >= 0.5f)
			result.sync = layer.sync;
		result.valid = true;
		return result;
	}

	VansPosePayload VansAnimationLayerMixer::ApplyDynamicAdditive(
		const VansPosePayload& base,
		const VansPosePayload& layer,
		const VansAnimationFrameVector<VansBoneTransform>& baseReference,
		const Skeleton& skeleton,
		const VansCompiledBoneMask& mask,
		float weight,
		VansRotationBlendSpace rotationSpace,bool linearRotationBlend)
	{
		VansPosePayload result = layer;
		if (!base.valid || !layer.valid || base.localPose.size() != layer.localPose.size()
			|| base.localPose.size() != baseReference.size()
			|| base.localPose.size() != mask.weights.size())
			return result;
		const float clampedWeight = std::clamp(weight, 0.0f, 1.0f);
		if (rotationSpace == VansRotationBlendSpace::Mesh)
		{
			if (!skeleton.ValidateTopology())
				return result;
			VansAnimationFrameVector<glm::quat> baseRotation(layer.localPose.size());
			VansAnimationFrameVector<glm::quat> layerRotation(layer.localPose.size());
			VansAnimationFrameVector<glm::quat> referenceRotation(layer.localPose.size());
			VansAnimationFrameVector<glm::quat> blendedRotation(layer.localPose.size());
			for (int boneIndex : skeleton.topologicalOrder)
			{
				const std::size_t index = static_cast<std::size_t>(boneIndex);
				const int parent = skeleton.bones[index].parentIndex;
				baseRotation[index] = glm::normalize((parent < 0 ? glm::quat(1, 0, 0, 0)
					: baseRotation[parent]) * base.localPose[index].rotation);
				layerRotation[index] = glm::normalize((parent < 0 ? glm::quat(1, 0, 0, 0)
					: layerRotation[parent]) * layer.localPose[index].rotation);
				referenceRotation[index] = glm::normalize((parent < 0 ? glm::quat(1, 0, 0, 0)
					: referenceRotation[parent]) * baseReference[index].rotation);
			}
			for (int boneIndex : skeleton.topologicalOrder)
			{
				const std::size_t index = static_cast<std::size_t>(boneIndex);
				const int parent = skeleton.bones[index].parentIndex;
				const float boneWeight = std::clamp(mask.weights[index] * clampedWeight, 0.0f, 1.0f);
				glm::quat meshRotation = layerRotation[index];
				if (boneWeight > (linearRotationBlend ? kLinearPoseWeightEpsilon : kLayerEpsilon))
				{
					result.localPose[index] = ApplyRelativeAdditive(
						layer.localPose[index], base.localPose[index], baseReference[index], boneWeight,linearRotationBlend);
					glm::quat delta = glm::normalize(baseRotation[index] * glm::inverse(referenceRotation[index]));
					const float sign = linearRotationBlend && delta.w < 0.0f ? -1.0f : 1.0f;
					if (!linearRotationBlend && delta.w < 0.0f) delta = -delta;
					meshRotation = glm::normalize((glm::quat(1, 0, 0, 0) * (sign * (1.0f - boneWeight))
						+ delta * boneWeight) * layerRotation[index]);
				}
				blendedRotation[index] = meshRotation;
				result.localPose[index].rotation = glm::normalize(
					(parent < 0 ? glm::quat(1, 0, 0, 0) : glm::inverse(blendedRotation[parent]))
					* meshRotation);
			}
			return result;
		}
		for (std::size_t index = 0; index < layer.localPose.size(); ++index)
		{
			const float boneWeight = std::clamp(mask.weights[index] * clampedWeight, 0.0f, 1.0f);
			if (boneWeight <= (linearRotationBlend ? kLinearPoseWeightEpsilon : kLayerEpsilon))
				continue;
			// Keep the overlay's authored pose and add only the Base movement
			// delta relative to the selected reference pose.  Root/pelvis/legs
			// are naturally excluded by the compiled upper-body mask.
			result.localPose[index] = ApplyRelativeAdditive(
				layer.localPose[index], base.localPose[index], baseReference[index], boneWeight,linearRotationBlend);
		}
		return result;
	}
}
