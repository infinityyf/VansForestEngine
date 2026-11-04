#include "VansPoseMath.h"
#include "VansBoneMask.h"

#include <../../GLM/gtc/matrix_transform.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <../../GLM/gtx/matrix_decompose.hpp>
#include <../../GLM/gtx/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace VansGraphics::VansPoseMath
{
    bool BuildReferenceModelTransforms(const Skeleton& skeleton,std::vector<glm::mat4>& output,std::string* error)
    {
        std::vector<glm::mat4> locals;locals.reserve(skeleton.bones.size());
        for(const auto& bone:skeleton.bones)locals.push_back(bone.localTransform);
        return BuildModelTransforms(locals,skeleton,output,error);
    }

	namespace
	{
		constexpr float kTransformEpsilon = 1.0e-6f;

		bool IsFinite(const glm::mat4& matrix)
		{
			for (int column = 0; column < 4; ++column)
			{
				for (int row = 0; row < 4; ++row)
				{
					if (!std::isfinite(matrix[column][row]))
						return false;
				}
			}
			return true;
		}

		bool IsFinite(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		bool IsFinite(const glm::quat& value)
		{
			return std::isfinite(value.w) && std::isfinite(value.x)
			    && std::isfinite(value.y) && std::isfinite(value.z);
		}

		glm::quat ShortestArcSlerp(glm::quat first, glm::quat second, float alpha)
		{
			first = glm::normalize(first);
			second = glm::normalize(second);
			if (glm::dot(first, second) < 0.0f)
				second = -second;
			return glm::normalize(glm::slerp(first, second, alpha));
		}

		template <typename LocalContainer, typename ModelContainer, typename ConvertLocal>
		bool BuildModelTransformsInternal(
			const LocalContainer& localTransforms,
			const Skeleton& skeleton,
			ModelContainer& outModelTransforms,
			ConvertLocal convertLocal,
			std::string* error)
		{
			if (localTransforms.size() != skeleton.bones.size())
			{
				if (error) *error = "local transform count does not match bone count";
				return false;
			}
			if (!skeleton.ValidateTopology(error))
				return false;

			outModelTransforms.resize(localTransforms.size());
			for (int boneIndex : skeleton.topologicalOrder)
			{
				const std::size_t index = static_cast<std::size_t>(boneIndex);
				const glm::mat4 local = convertLocal(localTransforms[index]);
				const int parentIndex = skeleton.bones[index].parentIndex;
				outModelTransforms[index] = parentIndex >= 0
					? outModelTransforms[static_cast<std::size_t>(parentIndex)] * local
					: local;
			}
			return true;
		}

		template <typename ModelContainer, typename LocalContainer>
		bool BuildLocalTransformsInternal(
			const ModelContainer& modelTransforms,
			const Skeleton& skeleton,
			LocalContainer& outLocalTransforms,
			std::string* error)
		{
			if (modelTransforms.size() != skeleton.bones.size())
			{
				if (error) *error = "model transform count does not match bone count";
				return false;
			}
			if (!skeleton.ValidateTopology(error))
				return false;

			outLocalTransforms.resize(modelTransforms.size());
			// Reverse topological order also makes in-place model-to-local safe:
			// every parent is still in model space while a child is converted.
			for (auto bone = skeleton.topologicalOrder.rbegin();
			     bone != skeleton.topologicalOrder.rend(); ++bone)
			{
				const std::size_t index = static_cast<std::size_t>(*bone);
				const glm::mat4 model = modelTransforms[index];
				const int parentIndex = skeleton.bones[index].parentIndex;
				outLocalTransforms[index] = parentIndex >= 0
					? glm::inverse(modelTransforms[static_cast<std::size_t>(parentIndex)]) * model
					: model;
			}
			return true;
		}
	}

	bool ApplyMaskedLocalDeltaPose(const VansAnimationFrameVector<VansBoneTransform>& base,
		const VansAnimationFrameVector<VansBoneTransform>& delta,const VansCompiledBoneMask& mask,
		float weight,VansAnimationFrameVector<VansBoneTransform>& output)
	{
		if(base.size()!=delta.size() || mask.weights.size()!=base.size() || mask.channelWeights.size()!=base.size()
			|| !std::isfinite(weight) || weight<0 || weight>1)return false;
		output=base;
		for(std::size_t bone=0;bone<base.size();++bone)
		{
			const auto channels=mask.channelWeights[bone];const float boneWeight=weight*mask.weights[bone];
			if(!std::isfinite(boneWeight) || boneWeight<0 || boneWeight>1 || !IsFinite(channels)
				|| glm::any(glm::lessThan(channels,glm::vec3(0))) || glm::any(glm::greaterThan(channels,glm::vec3(1))))return false;
			output[bone].translation=base[bone].translation+delta[bone].translation*(boneWeight*channels.x);
			output[bone].rotation=glm::normalize(ShortestArcSlerp(glm::quat(1,0,0,0),delta[bone].rotation,boneWeight*channels.y)*base[bone].rotation);
			output[bone].scale=base[bone].scale*glm::mix(glm::vec3(1),delta[bone].scale,boneWeight*channels.z);
		}
		return true;
	}

	bool MakeAdditiveDeltaPose(VansAnimationFrameVector<VansBoneTransform>& pose,
		const VansAnimationFrameVector<VansBoneTransform>& reference, const Skeleton& skeleton, VansAdditivePoseMode mode)
	{
		if(mode!=VansAdditivePoseMode::LocalSpherical && mode!=VansAdditivePoseMode::LocalLinear && mode!=VansAdditivePoseMode::MeshRotationLinear && mode!=VansAdditivePoseMode::LocalSphericalLeft)return false;
		if (pose.size()!=reference.size() || pose.size()!=skeleton.bones.size() || !skeleton.ValidateTopology()) return false;
		const bool mesh=mode==VansAdditivePoseMode::MeshRotationLinear;
		VansAnimationFrameVector<glm::quat> targetRotation(pose.size()), referenceRotation(pose.size());
		for (int i : skeleton.topologicalOrder)
		{
			const int parent=skeleton.bones[i].parentIndex;
			targetRotation[i]=!mesh || parent<0?pose[i].rotation:targetRotation[parent]*pose[i].rotation;
			referenceRotation[i]=!mesh || parent<0?reference[i].rotation:referenceRotation[parent]*reference[i].rotation;
			pose[i].rotation=glm::normalize(mode==VansAdditivePoseMode::LocalSpherical
				? glm::inverse(referenceRotation[i])*targetRotation[i] : targetRotation[i]*glm::inverse(referenceRotation[i]));
			pose[i].translation-=reference[i].translation;
			for (int axis=0;axis<3;++axis) pose[i].scale[axis]=std::abs(reference[i].scale[axis])>1e-8f ? pose[i].scale[axis]/reference[i].scale[axis] : 0;
		}
		return true;
	}

	bool ApplyAdditiveDeltaPose(const VansAnimationFrameVector<VansBoneTransform>& base,
		const VansAnimationFrameVector<VansBoneTransform>& additive, float weight,
		const Skeleton& skeleton, VansAnimationFrameVector<VansBoneTransform>& result, VansAdditivePoseMode mode)
	{
		if(!std::isfinite(weight) || (mode!=VansAdditivePoseMode::LocalSpherical && mode!=VansAdditivePoseMode::LocalLinear && mode!=VansAdditivePoseMode::MeshRotationLinear && mode!=VansAdditivePoseMode::LocalSphericalLeft))return false;
		if (base.size()!=additive.size() || base.size()!=skeleton.bones.size() || !skeleton.ValidateTopology()) return false;
		if (mode==VansAdditivePoseMode::LocalSpherical) {ApplyAdditivePose(base,additive,weight,result);return true;}
		if (mode==VansAdditivePoseMode::LocalSphericalLeft)
		{
			result=base;
			for (std::size_t bone=0;bone<base.size();++bone)
			{
				result[bone].rotation=glm::normalize(ShortestArcSlerp(glm::quat(1,0,0,0),additive[bone].rotation,weight)*base[bone].rotation);
				result[bone].translation=base[bone].translation+additive[bone].translation*weight;
				result[bone].scale=base[bone].scale*glm::mix(glm::vec3(1),additive[bone].scale,weight);
			}
			return true;
		}
		const bool mesh=mode==VansAdditivePoseMode::MeshRotationLinear;
		weight=std::clamp(weight,0.0f,1.0f);
		VansAnimationFrameVector<glm::quat> baseRotation(base.size()), finalRotation(base.size());
		result=base;
		for (int i : skeleton.topologicalOrder)
		{
			const int parent=skeleton.bones[i].parentIndex;
			baseRotation[i]=!mesh || parent<0?base[i].rotation:baseRotation[parent]*base[i].rotation;
			auto delta=additive[i].rotation; if (delta.w<0) delta=-delta;
			// 仅旋转转为组件空间，平移和缩放仍使用局部增量。
			const auto weighted=glm::quat(1,0,0,0)*(1-weight)+delta*weight;
			finalRotation[i]=glm::normalize(weighted*baseRotation[i]);
			result[i].rotation=!mesh || parent<0?finalRotation[i]:glm::normalize(glm::inverse(finalRotation[parent])*finalRotation[i]);
			result[i].translation=base[i].translation+additive[i].translation*weight;
			result[i].scale=base[i].scale*glm::mix(glm::vec3(1),additive[i].scale,weight);
		}
		return true;
	}

	bool TryDecompose(const glm::mat4& matrix, VansBoneTransform& outTransform)
	{
		if (!IsFinite(matrix))
			return false;

		glm::vec3 skew(0.0f);
		glm::vec4 perspective(0.0f);
		VansBoneTransform decomposed;
		if (!glm::decompose(matrix, decomposed.scale, decomposed.rotation,
		                    decomposed.translation, skew, perspective))
			return false;
		if (!IsFinite(decomposed.translation) || !IsFinite(decomposed.scale)
		    || !IsFinite(decomposed.rotation)
		    || glm::dot(decomposed.rotation, decomposed.rotation) <= kTransformEpsilon)
			return false;

		decomposed.rotation = glm::normalize(decomposed.rotation);
		outTransform = decomposed;
		return true;
	}

	glm::mat4 Compose(const VansBoneTransform& transform)
	{
		return glm::translate(glm::mat4(1.0f), transform.translation)
		    * glm::toMat4(glm::normalize(transform.rotation))
		    * glm::scale(glm::mat4(1.0f), transform.scale);
	}

	VansBoneTransform BlendTransforms(const VansBoneTransform& first,
	                                  const VansBoneTransform& second,
	                                  float alpha)
	{
		const float clampedAlpha = std::clamp(alpha, 0.0f, 1.0f);
		VansBoneTransform blended;
		blended.translation = glm::mix(first.translation, second.translation, clampedAlpha);
		blended.rotation = ShortestArcSlerp(first.rotation, second.rotation, clampedAlpha);
		blended.scale = glm::mix(first.scale, second.scale, clampedAlpha);
		return blended;
	}

	VansBoneTransform ApplyAdditiveTransform(const VansBoneTransform& base,
	                                         const VansBoneTransform& additive,
	                                         float weight,
	                                         const VansBoneTransform& reference)
	{
		const float clampedWeight = std::clamp(weight, 0.0f, 1.0f);
		if (clampedWeight <= 0.0f)
			return base;
		if (std::fabs(reference.scale.x) <= kTransformEpsilon
		    || std::fabs(reference.scale.y) <= kTransformEpsilon
		    || std::fabs(reference.scale.z) <= kTransformEpsilon)
			return base;

		const glm::vec3 translationDelta = additive.translation - reference.translation;
		glm::quat rotationDelta = glm::normalize(glm::inverse(reference.rotation) * additive.rotation);
		if (rotationDelta.w < 0.0f)
			rotationDelta = -rotationDelta;
		const glm::quat weightedRotationDelta = ShortestArcSlerp(
			glm::quat(1.0f, 0.0f, 0.0f, 0.0f), rotationDelta, clampedWeight);
		const glm::vec3 scaleRatio = additive.scale / reference.scale;

		VansBoneTransform result;
		result.translation = base.translation + translationDelta * clampedWeight;
		result.rotation = glm::normalize(base.rotation * weightedRotationDelta);
		result.scale = base.scale * glm::mix(glm::vec3(1.0f), scaleRatio, clampedWeight);
		return result;
	}

	void BlendPoses(const VansAnimationFrameVector<VansBoneTransform>& first,
	                const VansAnimationFrameVector<VansBoneTransform>& second,
	                float alpha,
	                VansAnimationFrameVector<VansBoneTransform>& outPose)
	{
		const size_t count = (std::min)(first.size(), second.size());
		outPose.resize(count);
		for (size_t index = 0; index < count; ++index)
			outPose[index] = BlendTransforms(first[index], second[index], alpha);
	}

	void ApplyAdditivePose(const VansAnimationFrameVector<VansBoneTransform>& base,
	                       const VansAnimationFrameVector<VansBoneTransform>& additive,
	                       float weight,
	                       VansAnimationFrameVector<VansBoneTransform>& outPose,
	                       const VansAnimationFrameVector<VansBoneTransform>* referencePose)
	{
		const size_t count = (std::min)(base.size(), additive.size());
		outPose.resize(count);
		for (size_t index = 0; index < count; ++index)
		{
			const VansBoneTransform reference = referencePose && index < referencePose->size()
				? (*referencePose)[index]
				: VansBoneTransform{};
			outPose[index] = ApplyAdditiveTransform(base[index], additive[index], weight, reference);
		}
	}

	void ToMatrices(const VansAnimationFrameVector<VansBoneTransform>& pose,
	                std::vector<glm::mat4>& outMatrices)
	{
		outMatrices.resize(pose.size());
		for (size_t index = 0; index < pose.size(); ++index)
			outMatrices[index] = Compose(pose[index]);
	}

	bool FromMatrices(const std::vector<glm::mat4>& matrices,
	                  VansAnimationFrameVector<VansBoneTransform>& outPose)
	{
		VansAnimationFrameVector<VansBoneTransform> converted(matrices.size());
		for (size_t index = 0; index < matrices.size(); ++index)
		{
			if (!TryDecompose(matrices[index], converted[index]))
				return false;
		}
		outPose = std::move(converted);
		return true;
	}

	bool BuildModelTransforms(const std::vector<glm::mat4>& localTransforms,
	                          const Skeleton& skeleton,
	                          std::vector<glm::mat4>& outModelTransforms,
	                          std::string* error)
	{
		return BuildModelTransformsInternal(
			localTransforms, skeleton, outModelTransforms,
			[](const glm::mat4& local) { return local; }, error);
	}

	bool BuildModelTransforms(const VansAnimationFrameVector<glm::mat4>& localTransforms,
	                          const Skeleton& skeleton,
	                          VansAnimationFrameVector<glm::mat4>& outModelTransforms,
	                          std::string* error)
	{
		return BuildModelTransformsInternal(
			localTransforms, skeleton, outModelTransforms,
			[](const glm::mat4& local) { return local; }, error);
	}

	bool BuildModelTransforms(const VansAnimationFrameVector<VansBoneTransform>& localPose,
	                          const Skeleton& skeleton,
	                          VansAnimationFrameVector<glm::mat4>& outModelTransforms,
	                          std::string* error)
	{
		return BuildModelTransformsInternal(
			localPose, skeleton, outModelTransforms,
			[](const VansBoneTransform& local) { return Compose(local); }, error);
	}

	bool BuildModelTransforms(const std::vector<VansBoneTransform>& localPose,
	                          const Skeleton& skeleton,
	                          std::vector<glm::mat4>& outModelTransforms,
	                          std::string* error)
	{
		return BuildModelTransformsInternal(
			localPose, skeleton, outModelTransforms,
			[](const VansBoneTransform& local) { return Compose(local); }, error);
	}

	bool BuildLocalTransforms(const std::vector<glm::mat4>& modelTransforms,
	                          const Skeleton& skeleton,
	                          std::vector<glm::mat4>& outLocalTransforms,
	                          std::string* error)
	{
		return BuildLocalTransformsInternal(
			modelTransforms, skeleton, outLocalTransforms, error);
	}

	bool BuildLocalTransforms(const VansAnimationFrameVector<glm::mat4>& modelTransforms,
	                          const Skeleton& skeleton,
	                          VansAnimationFrameVector<glm::mat4>& outLocalTransforms,
	                          std::string* error)
	{
		return BuildLocalTransformsInternal(
			modelTransforms, skeleton, outLocalTransforms, error);
	}

	glm::mat4 BlendTransforms(const glm::mat4& first, const glm::mat4& second, float alpha)
	{
		const float clampedAlpha = std::clamp(alpha, 0.0f, 1.0f);
		if (clampedAlpha <= 0.0f)
			return first;
		if (clampedAlpha >= 1.0f)
			return second;

		VansBoneTransform firstTransform;
		VansBoneTransform secondTransform;
		if (!TryDecompose(first, firstTransform) || !TryDecompose(second, secondTransform))
			return clampedAlpha < 0.5f ? first : second;

		return Compose(BlendTransforms(firstTransform, secondTransform, clampedAlpha));
	}

	glm::mat4 ApplyAdditiveTransform(const glm::mat4& base,
	                                 const glm::mat4& additive,
	                                 float weight,
	                                 const glm::mat4& reference)
	{
		const float clampedWeight = std::clamp(weight, 0.0f, 1.0f);
		if (clampedWeight <= 0.0f)
			return base;

		VansBoneTransform baseTransform;
		VansBoneTransform additiveTransform;
		VansBoneTransform referenceTransform;
		if (!TryDecompose(base, baseTransform)
		    || !TryDecompose(additive, additiveTransform)
		    || !TryDecompose(reference, referenceTransform))
			return base;

		return Compose(ApplyAdditiveTransform(baseTransform, additiveTransform,
		                                      clampedWeight, referenceTransform));
	}

	glm::mat4 ApplyMeshSpaceAdditiveTransform(const glm::mat4& baseModel,
	                                           const glm::mat4& additiveModel,
	                                           const glm::mat4& referenceModel,
	                                           float weight)
	{
		const float clampedWeight = std::clamp(weight, 0.0f, 1.0f);
		if (clampedWeight <= 0.0f)
			return baseModel;

		// The authored additive is expressed relative to the reference pose in
		// mesh space.  Interpolating the complete delta (translation, rotation,
		// and scale) from identity preserves UE's Apply Mesh Space Additive
		// semantics instead of treating translation as a local-space offset.
		const glm::mat4 delta = glm::inverse(referenceModel) * additiveModel;
		VansBoneTransform deltaTransform;
		if (!TryDecompose(delta, deltaTransform))
			return baseModel;
		const VansBoneTransform identity;
		const VansBoneTransform weightedDelta = BlendTransforms(
			identity, deltaTransform, clampedWeight);
		return baseModel * Compose(weightedDelta);
	}

}
