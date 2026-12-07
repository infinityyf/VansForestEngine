#include "VansAnimationRig.h"

#include "../VansPoseMath.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>
#include <unordered_set>

namespace VansGraphics
{
	namespace
	{
		constexpr float kAxisEpsilon = 1.0e-6f;

		bool Finite(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		bool Finite(const glm::quat& value)
		{
			return std::isfinite(value.w) && std::isfinite(value.x)
				&& std::isfinite(value.y) && std::isfinite(value.z);
		}

		bool ValidAxis(const glm::vec3& value)
		{
			return Finite(value) && glm::dot(value, value) > kAxisEpsilon * kAxisEpsilon;
		}

		bool IsContinuous(const Skeleton& skeleton, const std::vector<int>& bones)
		{
			for (std::size_t index = 1; index < bones.size(); ++index)
			{
				if (skeleton.bones[static_cast<std::size_t>(bones[index])].parentIndex
					!= bones[index - 1])
					return false;
			}
			return true;
		}

		std::string AttachmentProfileKey(
			const std::string& modelGuid,
			VansRigAttachmentParentKind parentKind,
			const std::string& anchorGuid)
		{
			return modelGuid + '\x1f'
				+ (parentKind == VansRigAttachmentParentKind::Bone ? "bone" : "socket")
				+ '\x1f' + anchorGuid;
		}
	}

	int VansCompiledAnimationRig::FindGoal(const std::string& id) const
	{
		const auto found = goalIndexById.find(id);
		return found == goalIndexById.end() ? -1 : found->second;
	}

	int VansCompiledAnimationRig::FindSocketByGuid(const std::string& guid) const
	{
		const auto found = socketIndexByGuid.find(guid);
		return found == socketIndexByGuid.end() ? -1 : found->second;
	}

	int VansCompiledAnimationRig::FindSocketByName(const std::string& name) const
	{
		const auto found = socketIndexByName.find(name);
		return found == socketIndexByName.end() ? -1 : found->second;
	}

	const VansCompiledRigAttachmentProfile*
	VansCompiledAnimationRig::FindAttachmentProfile(
		const std::string& modelGuid,
		VansRigAttachmentParentKind parentKind,
		const std::string& anchorGuid) const
	{
		const auto found = attachmentProfileIndexByKey.find(
			AttachmentProfileKey(modelGuid, parentKind, anchorGuid));
		if (found == attachmentProfileIndexByKey.end()
			|| found->second < 0
			|| found->second >= static_cast<int>(attachmentProfiles.size()))
		{
			return nullptr;
		}
		return &attachmentProfiles[static_cast<std::size_t>(found->second)];
	}

	int VansCompiledAnimationRig::FindChain(const std::string& id) const
	{
		const auto found = chainIndexById.find(id);
		return found == chainIndexById.end() ? -1 : found->second;
	}

	int VansCompiledAnimationRig::FindContact(const std::string& id) const
	{
		const auto found = contactIndexById.find(id);
		return found == contactIndexById.end() ? -1 : found->second;
	}

	int VansCompiledAnimationRig::FindRotationDistribution(const std::string& id) const
	{
		for (std::size_t i = 0; i < rotationDistributions.size(); ++i)
			if (rotationDistributions[i].id == id) return static_cast<int>(i);
		return -1;
	}

	int VansCompiledAnimationRig::FindSplineChain(const std::string& id) const
	{
		for (std::size_t i = 0; i < splineChains.size(); ++i)
			if (splineChains[i].id == id) return static_cast<int>(i);
		return -1;
	}

	const VansCompiledRigJointLimit* VansCompiledAnimationRig::FindJointLimit(int boneIndex) const
	{
		const auto found = std::find_if(jointLimits.begin(), jointLimits.end(),
			[boneIndex](const VansCompiledRigJointLimit& limit)
			{ return limit.boneIndex == boneIndex; });
		return found == jointLimits.end() ? nullptr : &*found;
	}

	bool VansAnimationRigCompiler::BuildRuntimeSkeleton(
		const VansAnimationRigAsset& asset,
		const Skeleton& importedSkeleton,
		Skeleton& outSkeleton,
		std::string& error)
	{
		error.clear();
		outSkeleton = importedSkeleton;
		// Hot reload may provide the preceding runtime skeleton. Rebuild from its
		// physical prefix so virtual bones cannot be appended twice.
		if (!outSkeleton.virtualBoneLinks.empty())
		{
			const int physicalCount = outSkeleton.virtualBoneLinks.front().boneIndex;
			if (physicalCount <= 0 || physicalCount > static_cast<int>(outSkeleton.bones.size()))
			{
				error = "Runtime Skeleton has an invalid virtual bone boundary";
				return false;
			}
			outSkeleton.bones.resize(static_cast<std::size_t>(physicalCount));
			for (BoneInfo& bone : outSkeleton.bones)
				bone.children.erase(std::remove_if(bone.children.begin(), bone.children.end(),
					[physicalCount](int child) { return child >= physicalCount; }), bone.children.end());
			outSkeleton.virtualBoneLinks.clear();
			outSkeleton.BuildTopologicalOrder();
			outSkeleton.RebuildIdentityMapsAndSignature();
		}
		if (!outSkeleton.ValidateTopology(&error))
			return false;
		// CPU 源代理与重定向需要完整骨架；GPU palette 容量由蒙皮绑定边界检查。
		std::vector<glm::mat4> bindLocal;
		bindLocal.reserve(outSkeleton.bones.size());
		for (const BoneInfo& bone : outSkeleton.bones)
			bindLocal.push_back(bone.localTransform);
		std::vector<glm::mat4> bindModel;
		if (!VansPoseMath::BuildModelTransforms(bindLocal, outSkeleton, bindModel, &error))
			return false;
		const int physicalCount = static_cast<int>(bindModel.size());
		for (const VansRigVirtualBoneDefinition& definition : asset.virtualBones)
		{
			const int parent = outSkeleton.FindBoneIndex(definition.sourceBone);
			const int target = outSkeleton.FindBoneIndex(definition.targetBone);
			if (definition.name.empty() || parent < 0 || target < 0
				|| outSkeleton.FindBoneIndex(definition.name) >= 0)
			{
				error = "Animation Rig virtual bone '" + definition.name
					+ "' requires a unique name and previously defined source/target bones";
				return false;
			}
			int source = parent;
			while (source >= physicalCount)
			{
				const auto link = std::find_if(outSkeleton.virtualBoneLinks.begin(),
					outSkeleton.virtualBoneLinks.end(), [source](const auto& candidate)
					{ return candidate.boneIndex == source; });
				if (link == outSkeleton.virtualBoneLinks.end())
				{
					error = "Animation Rig virtual bone source has no physical ancestor";
					return false;
				}
				source = link->targetBoneIndex;
			}
			const glm::mat4 local = glm::inverse(bindModel[static_cast<std::size_t>(source)])
				* bindModel[static_cast<std::size_t>(target)];
			VansBoneTransform decomposed;
			if (!VansPoseMath::TryDecompose(local, decomposed))
			{
				error = "Animation Rig virtual bone '" + definition.name
					+ "' has a non-decomposable bind transform";
				return false;
			}
			const int boneIndex = static_cast<int>(outSkeleton.bones.size());
			BoneInfo bone;
			bone.name = definition.name;
			bone.guid = "virtual:" + definition.name;
			bone.canonicalPath = outSkeleton.bones[static_cast<std::size_t>(parent)].canonicalPath
				+ "/" + definition.name;
			bone.parentIndex = parent;
			bone.localTransform = VansPoseMath::Compose(decomposed);
			bone.offsetMatrix = glm::inverse(bindModel[static_cast<std::size_t>(target)]);
			outSkeleton.bones.push_back(std::move(bone));
			outSkeleton.bones[static_cast<std::size_t>(parent)].children.push_back(boneIndex);
			outSkeleton.virtualBoneLinks.push_back({ boneIndex, source, target });
			bindModel.push_back(bindModel[static_cast<std::size_t>(parent)] * local);
			outSkeleton.RebuildIdentityMapsAndSignature();
		}
		outSkeleton.BuildTopologicalOrder();
		return outSkeleton.ValidateTopology(&error);
	}

	bool VansCompiledAnimationRig::BindSkeleton(
		const Skeleton& targetSkeleton,
		std::string& error)
	{
		error.clear();
		if (targetSkeleton.bones.empty())
		{
			error = "Animation Rig cannot bind an empty Skeleton";
			return false;
		}
		if (skeletonGuid != targetSkeleton.sourceSkeletonGuid
			|| skeletonSignature == 0
			|| skeletonSignature != targetSkeleton.ComputeSignature())
		{
			error = "Animation Rig '" + name
				+ "' was compiled for a different Skeleton layout or bind pose";
			return false;
		}
		skeleton = &targetSkeleton;
		return true;
	}

	bool VansAnimationRigCompiler::Compile(
		const VansAnimationRigAsset& asset,
		const Skeleton& skeleton,
		VansCompiledAnimationRig& outRig,
		std::string& error)
	{
		error.clear();
		outRig = {};
		if (asset.name.empty() || asset.skeletonGuid.empty() || skeleton.bones.empty()
			|| asset.skeletonGuid != skeleton.sourceSkeletonGuid)
		{
			error = "Animation Rig requires name, a non-empty Skeleton, and its exact skeletonGuid";
			return false;
		}
		if (!ValidAxis(asset.modelForward) || !ValidAxis(asset.modelUp))
		{
			error = "Animation Rig model axes must be finite non-zero vectors";
			return false;
		}
		const glm::vec3 forward = glm::normalize(asset.modelForward);
		const glm::vec3 up = glm::normalize(asset.modelUp);
		if (std::abs(glm::dot(forward, up)) > 0.05f)
		{
			error = "Animation Rig model forward/up axes must be orthogonal";
			return false;
		}

		outRig.name = asset.name;
		outRig.skeletonGuid = asset.skeletonGuid;
		outRig.skeletonSignature = skeleton.ComputeSignature();
		outRig.skeleton = &skeleton;
		outRig.modelForward = forward;
		outRig.modelUp = up;
		for (const auto& [semantic, boneName] : asset.semanticBones)
		{
			const int boneIndex = skeleton.FindBoneIndex(boneName);
			if (semantic.empty() || boneIndex < 0)
			{
				error = "Animation Rig semantic bone '" + semantic + "' cannot resolve '" + boneName + "'";
				return false;
			}
			outRig.semanticBoneIndices.emplace(semantic, boneIndex);
		}

		for (const VansRigSocketDefinition& source : asset.sockets)
		{
			const auto bone = skeleton.boneGuidToIndex.find(source.boneGuid);
			const float rotationLength = glm::length(source.rotationLocal);
			if (source.guid.empty() || source.name.empty() || source.boneGuid.empty()
				|| bone == skeleton.boneGuidToIndex.end()
				|| outRig.socketIndexByGuid.find(source.guid) != outRig.socketIndexByGuid.end()
				|| outRig.socketIndexByName.find(source.name) != outRig.socketIndexByName.end()
				|| !Finite(source.positionLocal) || !Finite(source.rotationLocal)
				|| !std::isfinite(rotationLength) || rotationLength <= kAxisEpsilon
				|| !Finite(source.scaleLocal)
				|| std::abs(source.scaleLocal.x) <= kAxisEpsilon
				|| std::abs(source.scaleLocal.y) <= kAxisEpsilon
				|| std::abs(source.scaleLocal.z) <= kAxisEpsilon)
			{
				error = "Animation Rig sockets require unique guid/name, a stable boneGuid, and finite local TRS";
				return false;
			}
			VansBoneTransform local;
			local.translation = source.positionLocal;
			local.rotation = glm::normalize(source.rotationLocal);
			local.scale = source.scaleLocal;
			const int socketIndex = static_cast<int>(outRig.sockets.size());
			outRig.socketIndexByGuid.emplace(source.guid, socketIndex);
			outRig.socketIndexByName.emplace(source.name, socketIndex);
			outRig.sockets.push_back({ source.guid, source.name, bone->second,
				VansPoseMath::Compose(local) });
		}

		std::unordered_set<std::string> attachmentProfileKeys;
		for (const VansRigAttachmentProfileDefinition& source : asset.attachmentProfiles)
		{
			const bool validParentKind =
				source.parentKind == VansRigAttachmentParentKind::Bone
				|| source.parentKind == VansRigAttachmentParentKind::Socket;
			const bool anchorExists = source.parentKind == VansRigAttachmentParentKind::Bone
				? skeleton.boneGuidToIndex.find(source.anchorGuid)
					!= skeleton.boneGuidToIndex.end()
				: outRig.socketIndexByGuid.find(source.anchorGuid)
					!= outRig.socketIndexByGuid.end();
			const float rotationLength = glm::length(source.rotationLocal);
			const std::string key = AttachmentProfileKey(
				source.modelGuid, source.parentKind, source.anchorGuid);
			if (source.modelGuid.empty() || source.anchorGuid.empty()
				|| !validParentKind || !anchorExists
				|| !attachmentProfileKeys.emplace(key).second
				|| !Finite(source.positionLocal) || !Finite(source.rotationLocal)
				|| !std::isfinite(rotationLength) || rotationLength <= kAxisEpsilon
				|| !Finite(source.scaleLocal)
				|| std::abs(source.scaleLocal.x) <= kAxisEpsilon
				|| std::abs(source.scaleLocal.y) <= kAxisEpsilon
				|| std::abs(source.scaleLocal.z) <= kAxisEpsilon)
			{
				error = "Animation Rig attachment profiles require a unique model/anchor, "
					"a resolvable Bone/Socket, and finite local TRS";
				return false;
			}
			const int profileIndex = static_cast<int>(outRig.attachmentProfiles.size());
			outRig.attachmentProfileIndexByKey.emplace(key, profileIndex);
			outRig.attachmentProfiles.push_back({
				source.modelGuid,
				source.parentKind,
				source.anchorGuid,
				source.positionLocal,
				glm::normalize(source.rotationLocal),
				source.scaleLocal });
		}

		for (const VansRigGoalDefinition& source : asset.goals)
		{
			const int effector = skeleton.FindBoneIndex(source.effectorBone);
			if (source.id.empty() || effector < 0
				|| outRig.goalIndexById.find(source.id) != outRig.goalIndexById.end())
			{
				error = "Animation Rig goals require unique ids and resolvable effector bones";
				return false;
			}
			outRig.goalIndexById.emplace(source.id, static_cast<int>(outRig.goals.size()));
			outRig.goals.push_back({ source.id, effector });
		}

		for (const VansRigChainDefinition& source : asset.chains)
		{
			if ((source.solver != VansRigSolverKind::Limb
					&& source.solver != VansRigSolverKind::CCD
					&& source.solver != VansRigSolverKind::FABRIK
					&& source.solver != VansRigSolverKind::Aim)
				|| source.id.empty() || source.bones.size() < (source.solver == VansRigSolverKind::Aim ? 1u : 2u)
				|| source.bones.size() > VansMaxProceduralChainBones
				|| outRig.chainIndexById.find(source.id) != outRig.chainIndexById.end())
			{
				error = "Animation Rig chains require unique ids and 2..64 bones (Aim permits one bone)";
				return false;
			}
			VansCompiledRigChain compiled;
			compiled.id = source.id;
			compiled.solver = source.solver;
			compiled.goalIndex = outRig.FindGoal(source.goal);
			compiled.poleAxisLocal = source.poleAxisLocal;
			compiled.softReachStartRatio = source.softReachStartRatio;
			compiled.maxStretchScale = source.maxStretchScale;
			compiled.weights = source.weights;
			compiled.solveWeights = source.solveWeights;
			compiled.maxStepDegrees = source.maxStepDegrees;
			compiled.forwardAxisLocal = source.forwardAxisLocal;
			compiled.upAxisLocal = source.upAxisLocal;
			if (compiled.goalIndex < 0)
			{
				error = "Animation Rig chain '" + source.id + "' references unknown goal '" + source.goal + "'";
				return false;
			}
			for (const std::string& boneName : source.bones)
			{
				const int bone = skeleton.FindBoneIndex(boneName);
				if (bone < 0)
				{
					error = "Animation Rig chain '" + source.id + "' references an unknown or ambiguous bone '" + boneName + "'";
					return false;
				}
				compiled.boneIndices.push_back(bone);
			}
			if (!IsContinuous(skeleton, compiled.boneIndices))
			{
				error = "Animation Rig chain '" + source.id + "' must follow the skeleton hierarchy without gaps";
				return false;
			}
			if (outRig.goals[static_cast<std::size_t>(compiled.goalIndex)].effectorBoneIndex
				!= compiled.boneIndices.back())
			{
				error = "Animation Rig chain '" + source.id + "' goal effector must equal the chain tip";
				return false;
			}
			if (compiled.solver == VansRigSolverKind::Limb
				&& (compiled.boneIndices.size() != 3 || !ValidAxis(compiled.poleAxisLocal)
					|| !compiled.weights.empty() || !compiled.solveWeights.empty()
					|| !std::isfinite(compiled.softReachStartRatio)
					|| compiled.softReachStartRatio <= 0.0f || compiled.softReachStartRatio > 1.0f
					|| !std::isfinite(compiled.maxStretchScale) || compiled.maxStretchScale < 1.0f))
			{
				error = "Limb chain '" + source.id + "' requires three bones, a pole axis, softReachStartRatio in (0,1], and maxStretchScale >= 1";
				return false;
			}
			if (compiled.solver == VansRigSolverKind::Limb)
			{
				compiled.poleAxisLocal = glm::normalize(compiled.poleAxisLocal);
				VansBoneTransform rootBindLocal;
				const int rootIndex = compiled.boneIndices.front();
				if (!VansPoseMath::TryDecompose(
					skeleton.bones[static_cast<std::size_t>(rootIndex)].localTransform,
					rootBindLocal))
				{
					error = "Limb chain '" + source.id
						+ "' root bind transform cannot define a stable pole frame";
					return false;
				}
				compiled.poleAxisParentLocal = glm::normalize(
					rootBindLocal.rotation * compiled.poleAxisLocal);
			}
			if (compiled.solver == VansRigSolverKind::Aim)
			{
				if (!compiled.solveWeights.empty()
					|| compiled.weights.size() != compiled.boneIndices.size()
					|| !ValidAxis(compiled.forwardAxisLocal) || !ValidAxis(compiled.upAxisLocal)
					|| std::abs(glm::dot(glm::normalize(compiled.forwardAxisLocal),
						glm::normalize(compiled.upAxisLocal))) > 0.05f
					|| std::any_of(compiled.weights.begin(), compiled.weights.end(),
						[](float value) { return !std::isfinite(value) || value < 0.0f; }))
				{
					error = "Aim chain '" + source.id + "' requires one non-negative weight per bone and valid local axes";
					return false;
				}
				const float sum = std::accumulate(compiled.weights.begin(), compiled.weights.end(), 0.0f);
				if (sum <= kAxisEpsilon)
				{
					error = "Aim chain '" + source.id + "' weights must have a positive sum";
					return false;
				}
				for (float& weight : compiled.weights)
					weight /= sum;
				compiled.forwardAxisLocal = glm::normalize(compiled.forwardAxisLocal);
				compiled.upAxisLocal -= compiled.forwardAxisLocal
					* glm::dot(compiled.upAxisLocal, compiled.forwardAxisLocal);
				compiled.upAxisLocal = glm::normalize(compiled.upAxisLocal);
			}
			if (compiled.solver == VansRigSolverKind::CCD
				|| compiled.solver == VansRigSolverKind::FABRIK)
			{
				if (!compiled.weights.empty()
					|| compiled.solveWeights.size() + 1 != compiled.boneIndices.size()
					|| std::any_of(compiled.solveWeights.begin(), compiled.solveWeights.end(),
						[](float value)
						{ return !std::isfinite(value) || value < 0.0f || value > 1.0f; })
					|| (compiled.solver == VansRigSolverKind::CCD
						&& (!std::isfinite(compiled.maxStepDegrees)
							|| compiled.maxStepDegrees <= 0.0f || compiled.maxStepDegrees > 180.0f)))
				{
					error = "CCD/FABRIK chain '" + source.id
						+ "' requires one solveWeight per movable bone; CCD also requires maxStepDegrees in (0,180]";
					return false;
				}
			}
			for (std::size_t index = 1; index < compiled.boneIndices.size(); ++index)
			{
				VansBoneTransform local;
				if (!VansPoseMath::TryDecompose(
					skeleton.bones[static_cast<std::size_t>(compiled.boneIndices[index])].localTransform, local))
				{
					error = "Animation Rig chain '" + source.id + "' has a non-decomposable rest transform";
					return false;
				}
				compiled.restSegmentLengths.push_back(glm::length(local.translation));
			}
			if (compiled.solver != VansRigSolverKind::Aim
				&& std::any_of(compiled.restSegmentLengths.begin(), compiled.restSegmentLengths.end(),
				[](float length) { return !std::isfinite(length) || length <= kAxisEpsilon; }))
			{
				error = "Animation Rig chain '" + source.id + "' contains a zero-length rest segment";
				return false;
			}
			outRig.chainIndexById.emplace(compiled.id, static_cast<int>(outRig.chains.size()));
			outRig.chains.push_back(std::move(compiled));
		}

		std::unordered_set<int> limitedBones;
		for (const VansRigJointLimitDefinition& source : asset.jointLimits)
		{
			const int boneIndex = skeleton.FindBoneIndex(source.bone);
			if ((source.kind != VansJointLimitKind::Hinge
					&& source.kind != VansJointLimitKind::SwingTwist
					&& source.kind != VansJointLimitKind::Locked)
				|| boneIndex < 0 || !limitedBones.insert(boneIndex).second
				|| (source.kind != VansJointLimitKind::Locked
					&& (!ValidAxis(source.axisLocal)
						|| !std::isfinite(source.minDegrees) || !std::isfinite(source.maxDegrees)
						|| source.minDegrees < -180.0f || source.maxDegrees > 180.0f
						|| source.minDegrees > source.maxDegrees))
				|| (source.kind == VansJointLimitKind::SwingTwist
					&& (!ValidAxis(source.swingReferenceAxisLocal)
						|| std::abs(glm::dot(glm::normalize(source.axisLocal),
							glm::normalize(source.swingReferenceAxisLocal))) > 0.05f
						|| !std::isfinite(source.swingLimitDegrees.x)
						|| !std::isfinite(source.swingLimitDegrees.y)
						|| source.swingLimitDegrees.x < 0.0f || source.swingLimitDegrees.x > 180.0f
						|| source.swingLimitDegrees.y < 0.0f || source.swingLimitDegrees.y > 180.0f)))
			{
				error = "Animation Rig joint limits require unique bones, valid axes, and ordered finite angles";
				return false;
			}
			VansBoneTransform rest;
			if (!VansPoseMath::TryDecompose(skeleton.bones[static_cast<std::size_t>(boneIndex)].localTransform, rest))
			{
				error = "Animation Rig joint limit rest transform cannot be decomposed";
				return false;
			}
			const glm::vec3 compiledAxis = source.kind == VansJointLimitKind::Locked
				? glm::vec3(1.0f, 0.0f, 0.0f) : glm::normalize(source.axisLocal);
			glm::vec3 compiledSwingReference(0.0f, 0.0f, 1.0f);
			if (source.kind == VansJointLimitKind::SwingTwist)
			{
				compiledSwingReference = source.swingReferenceAxisLocal
					- compiledAxis * glm::dot(source.swingReferenceAxisLocal, compiledAxis);
				compiledSwingReference = glm::normalize(compiledSwingReference);
			}
			outRig.jointLimits.push_back({ boneIndex, source.kind, compiledAxis,
				compiledSwingReference,
				rest.rotation, source.minDegrees, source.maxDegrees, source.swingLimitDegrees });
		}

		for (const auto& source : asset.rotationDistributions)
		{
			VansCompiledRotationDistribution profile;
			profile.id = source.id;
			profile.goalIndex = outRig.FindGoal(source.goal);
			profile.baseBoneIndex = skeleton.FindBoneIndex(source.baseBone);
			profile.baseFraction = source.baseFraction;
			const auto validFraction = [](float value) { return std::isfinite(value) && value >= 0 && value <= 1; };
			if (profile.id.empty() || outRig.FindRotationDistribution(profile.id) >= 0 ||
				profile.goalIndex < 0 || profile.baseBoneIndex < 0 || !validFraction(profile.baseFraction) ||
				source.recipients.size() > VansMaxProceduralChainBones)
			{ error = "Rotation Distribution requires a unique id, existing goal/base and fractions in [0, 1]: " + source.id; return false; }
			profile.tipBoneIndex = outRig.goals[profile.goalIndex].effectorBoneIndex;
			VansBoneTransform tipRest;
			if (skeleton.bones[profile.tipBoneIndex].parentIndex != profile.baseBoneIndex ||
				!VansPoseMath::TryDecompose(skeleton.bones[profile.tipBoneIndex].localTransform, tipRest) ||
				!ValidAxis(tipRest.translation))
			{ error = "Rotation Distribution goal effector must be a non-zero-length direct child of its base: " + source.id; return false; }
			profile.restTipRotationInBase = tipRest.rotation;
			std::unordered_set<int> recipients;
			std::unordered_map<int, int> depths;
			for (const auto& recipient : source.recipients)
			{
				const int index = skeleton.FindBoneIndex(recipient.bone);
				if (index < 0 || index == profile.baseBoneIndex || !recipients.insert(index).second ||
					!validFraction(recipient.fraction))
				{ error = "Rotation Distribution has a missing/duplicate recipient or invalid fraction: " + recipient.bone; return false; }
				glm::quat relative(1, 0, 0, 0);
				int depth = 0, bone = index;
				for (; bone >= 0 && bone != profile.baseBoneIndex; bone = skeleton.bones[bone].parentIndex)
				{
					VansBoneTransform rest;
					if (bone == profile.tipBoneIndex || ++depth > static_cast<int>(skeleton.bones.size()) ||
						!VansPoseMath::TryDecompose(skeleton.bones[bone].localTransform, rest))
					{ error = "Rotation recipients must be base descendants outside the effector subtree: " + recipient.bone; return false; }
					relative = glm::normalize(rest.rotation * relative);
				}
				if (bone != profile.baseBoneIndex)
				{ error = "Rotation recipient is not a descendant of its base: " + recipient.bone; return false; }
				depths[index] = depth;
				profile.recipients.push_back({index, recipient.fraction, relative});
			}
			// 父先子后写入组件旋转，避免层级继承把总份额重复叠加。
			std::stable_sort(profile.recipients.begin(), profile.recipients.end(),
				[&](const auto& a, const auto& b) { return depths[a.boneIndex] < depths[b.boneIndex]; });
			outRig.rotationDistributions.push_back(std::move(profile));
		}

		if (!asset.splineChains.empty())
		{
			std::vector<glm::mat4> bindModel;
			if (!VansPoseMath::BuildReferenceModelTransforms(skeleton, bindModel, &error)) return false;
			for (const auto& source : asset.splineChains)
			{
				if (source.id.empty() || outRig.FindSplineChain(source.id) >= 0
					|| source.bones.size() < 3 || source.bones.size() > VansMaxProceduralChainBones
					|| !ValidAxis(source.rootUpAxisLocal))
				{ error = "Spline chain requires a unique id, 3-64 joints and a valid root Up: " + source.id; return false; }
				VansCompiledSplineChain chain;
				chain.id = source.id;
				std::unordered_set<int> seen;
				for (const auto& identity : source.bones)
				{
					const int bone = skeleton.FindBoneIndex(identity);
					if (bone < 0 || !seen.insert(bone).second || outRig.FindJointLimit(bone))
					{ error = "Spline chain has a missing/duplicate bone or unsupported joint limit: " + identity; return false; }
					chain.boneIndices.push_back(bone);
				}
				if (!IsContinuous(skeleton, chain.boneIndices))
				{ error = "Spline chain must follow direct parent-child order: " + source.id; return false; }
				const int root = chain.boneIndices.front(), parent = skeleton.bones[root].parentIndex;
				VansBoneTransform rootRest, parentRest;
				if (!VansPoseMath::TryDecompose(bindModel[root], rootRest)
					|| (parent >= 0 && !VansPoseMath::TryDecompose(bindModel[parent], parentRest)))
				{ error = "Spline root reference transform cannot be decomposed"; return false; }
				glm::vec3 up = rootRest.rotation * glm::normalize(source.rootUpAxisLocal);
				chain.rootUpAxisParentLocal = glm::inverse(parentRest.rotation) * up;
				glm::vec3 previousDirection(0);
				for (std::size_t i = 0; i + 1 < chain.boneIndices.size(); ++i)
				{
					const int bone = chain.boneIndices[i], child = chain.boneIndices[i + 1];
					glm::vec3 direction = glm::vec3(bindModel[child][3] - bindModel[bone][3]);
					if (!ValidAxis(direction))
					{ error = "Spline chain has a zero-length bind segment: " + source.id; return false; }
					direction = glm::normalize(direction);
					if (i)
					{
						const float dot = glm::dot(previousDirection, direction);
						if (dot < -0.9999f)
						{ error = "Spline bind chain has an ambiguous reversed direction"; return false; }
						const glm::vec3 cross = glm::cross(previousDirection, direction);
						up = glm::normalize(glm::quat(1 + dot, cross.x, cross.y, cross.z)) * up;
					}
					up -= direction * glm::dot(up, direction);
					if (!ValidAxis(up))
					{ error = "Spline root Up is parallel to its bind segment; choose another local axis"; return false; }
					up = glm::normalize(up);
					VansBoneTransform rest;
					if (!VansPoseMath::TryDecompose(bindModel[bone], rest))
					{ error = "Spline bind frame cannot be decomposed"; return false; }
					chain.referenceUpLocal.push_back(glm::inverse(rest.rotation) * up);
					previousDirection = direction;
				}
				outRig.splineChains.push_back(std::move(chain));
			}
		}

		for (const VansRigContactDefinition& source : asset.contacts)
		{
			VansCompiledRigContact contact;
			contact.id = source.id;
			contact.chainIndex = outRig.FindChain(source.chain);
			contact.footBoneIndex = skeleton.FindBoneIndex(source.footBone);
			contact.ballBoneIndex = source.ballBone.empty() ? -1 : skeleton.FindBoneIndex(source.ballBone);
			contact.soleForwardLocal = source.soleForwardLocal;
			contact.soleNormalLocal = source.soleNormalLocal;
			contact.soleSamplesLocal = source.soleSamplesLocal;
			contact.heelPivotLocal = source.heelPivotLocal;
			contact.ballPivotLocal = source.ballPivotLocal;
			contact.anklePivotLocal = source.anklePivotLocal;
			contact.sweepRadius = source.sweepRadius;
			if (contact.id.empty() || outRig.contactIndexById.find(contact.id) != outRig.contactIndexById.end()
				|| contact.chainIndex < 0 || contact.footBoneIndex < 0
				|| outRig.chains[static_cast<std::size_t>(contact.chainIndex)].boneIndices.back()
					!= contact.footBoneIndex
				|| outRig.chains[static_cast<std::size_t>(contact.chainIndex)].solver
					!= VansRigSolverKind::Limb
				|| outRig.FindGoal(contact.id) < 0
				|| outRig.chains[static_cast<std::size_t>(contact.chainIndex)].goalIndex
					!= outRig.FindGoal(contact.id)
				|| (!source.ballBone.empty() && (contact.ballBoneIndex < 0
					|| skeleton.bones[static_cast<std::size_t>(contact.ballBoneIndex)].parentIndex
						!= contact.footBoneIndex))
				|| !ValidAxis(contact.soleForwardLocal) || !ValidAxis(contact.soleNormalLocal)
				|| std::abs(glm::dot(glm::normalize(contact.soleForwardLocal),
					glm::normalize(contact.soleNormalLocal))) > 0.05f
				|| contact.soleSamplesLocal.size() < 3
				|| !std::isfinite(contact.sweepRadius) || contact.sweepRadius < 0.0f)
			{
				error = "Animation Rig contact '" + source.id + "' has invalid chain, bones, geometry, or radius";
				return false;
			}
			std::unordered_set<std::string> sampleIds;
			for (const VansRigSoleSample& sample : contact.soleSamplesLocal)
			{
				if (sample.id.empty() || !sampleIds.insert(sample.id).second || !Finite(sample.positionLocal))
				{
					error = "Animation Rig contact samples require unique ids and finite positions";
					return false;
				}
			}
			bool nonCollinear = false;
			glm::vec3 soleNormal(0.0f);
			for (std::size_t first = 1; first + 1 < contact.soleSamplesLocal.size() && !nonCollinear; ++first)
			{
				const glm::vec3 a = contact.soleSamplesLocal[first].positionLocal
					- contact.soleSamplesLocal[0].positionLocal;
				const glm::vec3 b = contact.soleSamplesLocal[first + 1].positionLocal
					- contact.soleSamplesLocal[0].positionLocal;
				soleNormal = glm::cross(a, b);
				nonCollinear = glm::length(soleNormal) > kAxisEpsilon;
			}
			if (!nonCollinear || !Finite(contact.heelPivotLocal) || !Finite(contact.ballPivotLocal)
				|| !Finite(contact.anklePivotLocal))
			{
				error = "Animation Rig contact '" + source.id + "' requires finite, non-collinear sole geometry";
				return false;
			}
			contact.soleForwardLocal = glm::normalize(contact.soleForwardLocal);
			contact.soleNormalLocal = glm::normalize(contact.soleNormalLocal);
			contact.soleForwardLocal -= contact.soleNormalLocal
				* glm::dot(contact.soleForwardLocal, contact.soleNormalLocal);
			contact.soleForwardLocal = glm::normalize(contact.soleForwardLocal);
			const float planeAgreement = std::abs(glm::dot(
				glm::normalize(soleNormal), contact.soleNormalLocal));
			const glm::vec3 planePoint = contact.soleSamplesLocal.front().positionLocal;
			float maxPlaneResidual = 0.0f;
			for (const VansRigSoleSample& sample : contact.soleSamplesLocal)
				maxPlaneResidual = std::max(maxPlaneResidual,
					std::abs(glm::dot(sample.positionLocal - planePoint,
						contact.soleNormalLocal)));
			if (planeAgreement < 0.999f || maxPlaneResidual > 1.0e-3f)
			{
				error = "Animation Rig contact '" + source.id
					+ "' soleNormalLocal does not match its authored sole plane";
				return false;
			}
			outRig.contactIndexById.emplace(contact.id, static_cast<int>(outRig.contacts.size()));
			outRig.contacts.push_back(std::move(contact));
		}
		return true;
	}
}
