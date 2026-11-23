#include "AnimationPreviewRigAuthoringService.h"

#include "../../AnimationCore/Storage/VansAnimationRigStorage.h"
#include "../../AnimationCore/VansAnimationController.h"
#include "../../AssetCore/VansAssetGuid.h"
#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../SceneRuntime/Transform/VansTransformGraph.h"

#include <../../GLM/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <nlohmann/json.hpp>
#include <optional>
#include <unordered_map>
#include <utility>

namespace Vans::EditorAPI
{
	namespace
	{
		struct RigSessionState
		{
			AnimationPreviewWriteToken writeToken;
			VansGraphics::VansAnimationRigAsset workingAsset;
			std::optional<VansGraphics::VansCompiledAnimationRig> originalCompiledRig;
			nlohmann::json savedDefinition;
			std::string rigAssetGuid;
			std::string rigAssetPath;
			std::uint64_t revision = 0;
			bool overrideActive = false;
			bool dirty = false;
		};

		bool Matches(
			AnimationPreviewWriteToken writeToken,
			const RigSessionState& state)
		{
			return writeToken.sessionId == state.writeToken.sessionId
				&& writeToken.sceneContentRevision == state.writeToken.sceneContentRevision;
		}

		Vec3 ToDTO(const glm::vec3& value)
		{
			return { value.x, value.y, value.z };
		}

		glm::vec3 ToNative(const Vec3& value)
		{
			return { value.x, value.y, value.z };
		}

		RuntimeTransformSnapshot MakeSnapshot(
			const glm::mat4& matrix,
			RuntimeTransformSpace space)
		{
			RuntimeTransformSnapshot result;
			VansLocalTransform transform;
			if (!VansLocalTransform::TryFromMatrix(matrix, transform))
				return result;
			result.available = true;
			result.space = space;
			result.position = ToDTO(transform.position);
            result.rotation={transform.rotation.x,transform.rotation.y,transform.rotation.z,transform.rotation.w};
			result.scale = ToDTO(transform.scale);
			return result;
		}

		bool MakeMatrix(
			const RuntimeTransformSnapshot& snapshot,
			glm::mat4& matrix,
			std::string& error)
		{
			const glm::vec3 position = ToNative(snapshot.position);
            const glm::quat rotation(snapshot.rotation.w,snapshot.rotation.x,snapshot.rotation.y,snapshot.rotation.z);
			const glm::vec3 scale = ToNative(snapshot.scale);
			auto finite = [](const glm::vec3& value)
			{
				return std::isfinite(value.x) && std::isfinite(value.y)
					&& std::isfinite(value.z);
			};
            if (!finite(position) || !IsUnitQuaternion(snapshot.rotation) || !finite(scale))
			{
				error = "Transform contains a non-finite value";
				return false;
			}
			VansLocalTransform transform;
			transform.position = position;
            transform.rotation=rotation;
			transform.scale = scale;
			matrix = transform.ToMatrix();
			return true;
		}

		std::vector<glm::mat4> ResolveGlobals(
			const VansGraphics::Skeleton& skeleton,
			const VansGraphics::VansAnimationController& controller)
		{
			if (controller.GetCachedGlobalTransforms().size() == skeleton.bones.size())
				return controller.GetCachedGlobalTransforms();
			std::vector<glm::mat4> globals(skeleton.bones.size(), glm::mat4(1.0f));
			auto accumulate = [&](int index)
			{
				if (index < 0 || index >= static_cast<int>(skeleton.bones.size()))
					return;
				const auto& bone = skeleton.bones[static_cast<std::size_t>(index)];
				globals[static_cast<std::size_t>(index)] = bone.parentIndex >= 0
					&& bone.parentIndex < static_cast<int>(globals.size())
					? globals[static_cast<std::size_t>(bone.parentIndex)] * bone.localTransform
					: bone.localTransform;
			};
			if (!skeleton.topologicalOrder.empty())
				for (const int index : skeleton.topologicalOrder) accumulate(index);
			else
				for (int index = 0; index < static_cast<int>(skeleton.bones.size()); ++index)
					accumulate(index);
			return globals;
		}
	}

	struct AnimationPreviewRigAuthoringService::Impl
	{
		std::unordered_map<AnimationPreviewSessionId, RigSessionState> sessions;
	};

	AnimationPreviewRigAuthoringService::AnimationPreviewRigAuthoringService()
		: m_Impl(std::make_unique<Impl>())
	{
	}

	AnimationPreviewRigAuthoringService::~AnimationPreviewRigAuthoringService() = default;

	bool AnimationPreviewRigAuthoringService::BeginSession(
		AnimationPreviewWriteToken writeToken,
		VansGraphics::VansAnimationController& controller,
		std::string& error)
	{
		error.clear();
		const auto* compiledRig = controller.GetAnimationRig();
		if (!compiledRig)
		{
			error = "Animation preview target has no compiled Animation Rig";
			return false;
		}
		if (controller.GetAnimationRigAssetGuid().empty())
		{
			error = "Animation preview target has no Animation Rig asset identity";
			return false;
		}
		VansAssetGuid rigGuid;
		if (!VansAssetGuid::TryParse(controller.GetAnimationRigAssetGuid(), rigGuid))
		{
			error = "Animation preview target has an invalid Animation Rig asset GUID";
			return false;
		}
		auto& project = VansProjectManager::Get();
		const auto rigAsset = project.GetAssetObjectRepository()
			.ResolveLatest<VansGraphics::VansAnimationRigAsset>(rigGuid);
		if (!rigAsset)
		{
			error = "Animation Rig memory object is unavailable for preview authoring";
			return false;
		}
		// 场景控制器由内存对象编译，不携带作者文件路径。只在工具层解析保存目标，
		// 并使用作者文档而非 cooked artifact；开始预览时不重新读取 Rig 文件。
		const auto record = project.FindAssetRecord(rigGuid);
		if (!record || record->type != VansAssetType::AnimationRig)
		{
			error = "Animation Rig asset record is unavailable for preview authoring";
			return false;
		}
		std::filesystem::path authoringPath = record->authoringPath.empty()
			? record->sourcePath : record->authoringPath;
		if (record->memoryOnly || record->state == VansAssetState::Missing
			|| authoringPath.empty())
		{
			error = "Animation Rig has no authoring document for Socket editing";
			return false;
		}
		if (authoringPath.is_relative())
		{
			if (!project.IsProjectLoaded())
			{
				error = "Animation Rig authoring document requires a loaded project root";
				return false;
			}
			authoringPath = std::filesystem::path(project.GetProjectRootPath()) / authoringPath;
		}
		RigSessionState state;
		state.writeToken = writeToken;
		state.workingAsset = *rigAsset;
		state.originalCompiledRig = *compiledRig;
		if (!VansGraphics::VansAnimationRigStorage::SerializeToJsonObject(*rigAsset, state.savedDefinition, error))
			return false;
		state.rigAssetGuid = controller.GetAnimationRigAssetGuid();
		state.rigAssetPath = authoringPath.lexically_normal().string();
		m_Impl->sessions.insert_or_assign(writeToken.sessionId, std::move(state));
		return true;
	}

	AnimationPreviewRigSnapshot AnimationPreviewRigAuthoringService::GetSnapshot(
		const AnimationPreviewRigContext& context,
		const VansGraphics::VansAnimationController& controller,
		const VansGraphics::Skeleton& skeleton)
	{
		AnimationPreviewRigSnapshot snapshot;
		snapshot.sessionId = context.writeToken.sessionId;
		snapshot.sceneContentRevision = context.writeToken.sceneContentRevision;
		snapshot.entityGuid = context.entityGuid;
		snapshot.animationComponentGuid = context.animationComponentGuid;
		auto found = m_Impl->sessions.find(context.writeToken.sessionId);
		if (found == m_Impl->sessions.end() || !Matches(context.writeToken, found->second))
		{
			snapshot.diagnostic = "Animation preview Rig session is unavailable";
			return snapshot;
		}
		const RigSessionState& state = found->second;
		snapshot.rigRevision = state.revision;
		snapshot.rigDirty = state.dirty;
		if (skeleton.bones.empty() || !controller.GetAnimationRig())
		{
			snapshot.diagnostic = "Animation preview Rig target is unavailable";
			return snapshot;
		}
		snapshot.available = true;
		snapshot.targetSkeletonGuid = skeleton.sourceSkeletonGuid;
		snapshot.rigAssetGuid = state.rigAssetGuid;
		snapshot.rigAssetPath = state.rigAssetPath;
		snapshot.retargetEnabled = context.retargetEnabled;
		snapshot.retargetProfilePath = context.retargetProfilePath;
		snapshot.retargetSourceModelPath = context.retargetSourceModelPath;
		snapshot.retargetSourceAnimatorPath = context.retargetSourceAnimatorPath;
		const auto globals = ResolveGlobals(skeleton, controller);
		const auto* compiledRig = controller.GetAnimationRig();
		snapshot.sockets.reserve(state.workingAsset.sockets.size());
		for (const auto& definition : state.workingAsset.sockets)
		{
			const int index = compiledRig->FindSocketByGuid(definition.guid);
			if (index < 0 || index >= static_cast<int>(compiledRig->sockets.size()))
				continue;
			const auto& compiled = compiledRig->sockets[static_cast<std::size_t>(index)];
			if (compiled.boneIndex < 0 || compiled.boneIndex >= static_cast<int>(globals.size()))
				continue;
			AnimationPreviewSocketSnapshot item;
			item.guid = definition.guid;
			item.name = definition.name;
			item.boneGuid = definition.boneGuid;
			item.parentBoneIndex = compiled.boneIndex;
			const glm::mat4 local = compiled.localTransform;
			const glm::mat4 model = globals[static_cast<std::size_t>(compiled.boneIndex)] * local;
			item.localTransform = MakeSnapshot(local, RuntimeTransformSpace::Local);
			item.modelTransform = MakeSnapshot(model, RuntimeTransformSpace::Model);
			item.worldTransform = MakeSnapshot(context.ownerWorld * model, RuntimeTransformSpace::World);
			snapshot.sockets.push_back(std::move(item));
		}
		snapshot.attachmentProfiles.reserve(state.workingAsset.attachmentProfiles.size());
		for (const auto& definition : state.workingAsset.attachmentProfiles)
		{
			VansLocalTransform local;
			local.position = definition.positionLocal;
			local.rotation = definition.rotationLocal;
			local.scale = definition.scaleLocal;
			AnimationPreviewAttachmentProfileSnapshot item;
			item.modelGuid = definition.modelGuid;
			item.parentKind = definition.parentKind ==
				VansGraphics::VansRigAttachmentParentKind::Bone
				? RuntimeParentKind::Bone : RuntimeParentKind::Socket;
			item.anchorGuid = definition.anchorGuid;
			item.localTransform = MakeSnapshot(
				local.ToMatrix(), RuntimeTransformSpace::Local);
			snapshot.attachmentProfiles.push_back(std::move(item));
		}
		return snapshot;
	}

	bool AnimationPreviewRigAuthoringService::GetWorkingCanonicalJson(
		AnimationPreviewSessionId sessionId,
		std::string& canonicalJson,
		std::string& error)
	{
		canonicalJson.clear();
		error.clear();
		auto found = m_Impl->sessions.find(sessionId);
		if (found == m_Impl->sessions.end())
		{
			error = "Animation preview Rig session is unavailable";
			return false;
		}
		nlohmann::json root;
		if (!VansGraphics::VansAnimationRigStorage::SerializeToJsonObject(
			found->second.workingAsset, root, error))
			return false;
		canonicalJson = root.dump(4);
		return true;
	}

	AnimationPreviewRigEditResult AnimationPreviewRigAuthoringService::SetDefinition(
		const AnimationPreviewRigContext& context,
		VansGraphics::VansAnimationController& controller,
		const VansGraphics::Skeleton& skeleton,
		std::uint64_t expectedRevision,
		const std::string& canonicalJson)
	{
		AnimationPreviewRigEditResult result;
		auto found = m_Impl->sessions.find(context.writeToken.sessionId);
		if (found == m_Impl->sessions.end() || !Matches(context.writeToken, found->second)
			|| found->second.revision != expectedRevision)
		{ result.message = "Animation Rig context or revision expired"; return result; }
		auto& state = found->second;
		VansGraphics::VansAnimationRigAsset candidate;
		nlohmann::json requested;
		bool definitionChanged;
		try
		{
			requested = nlohmann::json::parse(canonicalJson);
			nlohmann::json current;
			if (!VansGraphics::VansAnimationRigStorage::SerializeToJsonObject(state.workingAsset, current, result.message))
				return result;
			definitionChanged = requested != current;
			if (!VansGraphics::VansAnimationRigStorage::DeserializeFromJsonObject(requested, candidate, result.message))
				return result;
		}
		catch (const std::exception& exception) {result.message=exception.what();return result;}
		VansGraphics::VansCompiledAnimationRig compiled;
		if (!VansGraphics::VansAnimationRigCompiler::Compile(candidate,skeleton,compiled,result.message)
			|| !controller.ReplaceAnimationRig(std::move(compiled),result.message))
		{result.usingLastGoodRig=true;return result;}
		state.workingAsset = std::move(candidate);
		// 场景控制器可能仍使用旧版 Rig。即使工作定义相同，也同步预览并保留停止后的恢复入口。
		state.overrideActive = true;
		state.dirty = requested != state.savedDefinition;
		if (definitionChanged)
			++state.revision;
		result.acceptedRevision = state.revision;
		result.success=true;
		result.message = definitionChanged ? "Animation Rig working definition applied" : "Animation Rig definition is unchanged";
		return result;
	}

	AnimationPreviewRigEditResult AnimationPreviewRigAuthoringService::SetSocketTransform(
		const AnimationPreviewRigContext& context,
		VansGraphics::VansAnimationController& controller,
		const VansGraphics::Skeleton& skeleton,
		const AnimationPreviewRigSocketTransformRequest& request)
	{
		AnimationPreviewRigEditResult result;
		auto found = m_Impl->sessions.find(context.writeToken.sessionId);
		if (found == m_Impl->sessions.end() || !Matches(context.writeToken, found->second))
		{
			result.message = "Animation preview Rig session is unavailable";
			return result;
		}
		RigSessionState& state = found->second;
		result.acceptedRevision = state.revision;
		if (request.expectedRigRevision != state.revision)
		{
			result.message = "Stale Animation Rig edit revision was rejected";
			result.usingLastGoodRig = state.overrideActive;
			return result;
		}
		auto definition = std::find_if(
			state.workingAsset.sockets.begin(), state.workingAsset.sockets.end(),
			[&](const auto& socket) { return socket.guid == request.socketGuid; });
		if (definition == state.workingAsset.sockets.end())
		{
			result.message = "Animation Rig socket does not exist";
			return result;
		}
		const auto bone = skeleton.boneGuidToIndex.find(definition->boneGuid);
		if (bone == skeleton.boneGuidToIndex.end())
		{
			result.message = "Animation Rig socket parent bone is not in the target Skeleton";
			return result;
		}
		glm::mat4 desired;
		if (!MakeMatrix(request.transform, desired, result.message))
			return result;
		const auto globals = ResolveGlobals(skeleton, controller);
		glm::mat4 parent = globals[static_cast<std::size_t>(bone->second)];
		if (request.space == RuntimeTransformSpace::World)
			parent = context.ownerWorld * parent;
		const glm::mat4 localMatrix = request.space == RuntimeTransformSpace::Local
			? desired : glm::inverse(parent) * desired;
		VansLocalTransform local;
		if (!VansLocalTransform::TryFromMatrix(localMatrix, local))
		{
			result.message = "Socket transform cannot be represented as Local TRS without shear";
			result.usingLastGoodRig = true;
			return result;
		}
		auto candidateAsset = state.workingAsset;
		auto candidate = std::find_if(
			candidateAsset.sockets.begin(), candidateAsset.sockets.end(),
			[&](const auto& socket) { return socket.guid == request.socketGuid; });
		candidate->positionLocal = local.position;
		candidate->rotationLocal = local.rotation;
		candidate->scaleLocal = local.scale;
		VansGraphics::VansCompiledAnimationRig candidateRig;
		if (!VansGraphics::VansAnimationRigCompiler::Compile(
			candidateAsset, skeleton, candidateRig, result.message)
			|| !controller.ReplaceAnimationRig(std::move(candidateRig), result.message))
		{
			result.usingLastGoodRig = true;
			return result;
		}
		state.workingAsset = std::move(candidateAsset);
		state.revision++;
		state.overrideActive = true;
		state.dirty = true;
		result.success = true;
		result.acceptedRevision = state.revision;
		result.message = "Animation Rig socket preview updated";
		return result;
	}

	AnimationPreviewRigEditResult AnimationPreviewRigAuthoringService::SetAttachmentProfile(
		const AnimationPreviewRigContext& context,
		VansGraphics::VansAnimationController& controller,
		const VansGraphics::Skeleton& skeleton,
		const AnimationPreviewRigAttachmentProfileRequest& request)
	{
		AnimationPreviewRigEditResult result;
		auto found = m_Impl->sessions.find(context.writeToken.sessionId);
		if (found == m_Impl->sessions.end() || !Matches(context.writeToken, found->second))
		{
			result.message = "Animation preview Rig session is unavailable";
			return result;
		}
		RigSessionState& state = found->second;
		result.acceptedRevision = state.revision;
		if (request.expectedRigRevision != state.revision)
		{
			result.message = "Stale Animation Rig attachment profile revision was rejected";
			result.usingLastGoodRig = state.overrideActive;
			return result;
		}
		if (request.modelGuid.empty() || request.anchorGuid.empty()
			|| (request.parentKind != RuntimeParentKind::Bone
				&& request.parentKind != RuntimeParentKind::Socket))
		{
			result.message = "Attachment profile requires a Model and a Bone/Socket anchor";
			return result;
		}
		const bool anchorExists = request.parentKind == RuntimeParentKind::Bone
			? skeleton.boneGuidToIndex.find(request.anchorGuid)
				!= skeleton.boneGuidToIndex.end()
			: std::any_of(state.workingAsset.sockets.begin(), state.workingAsset.sockets.end(),
				[&](const auto& socket) { return socket.guid == request.anchorGuid; });
		if (!anchorExists)
		{
			result.message = "Attachment profile anchor does not exist in the target Rig";
			return result;
		}
		auto matches = [&](const VansGraphics::VansRigAttachmentProfileDefinition& profile)
		{
			const auto parentKind = request.parentKind == RuntimeParentKind::Bone
				? VansGraphics::VansRigAttachmentParentKind::Bone
				: VansGraphics::VansRigAttachmentParentKind::Socket;
			return profile.modelGuid == request.modelGuid
				&& profile.parentKind == parentKind
				&& profile.anchorGuid == request.anchorGuid;
		};
		auto candidateAsset = state.workingAsset;
		auto profile = std::find_if(candidateAsset.attachmentProfiles.begin(),
			candidateAsset.attachmentProfiles.end(), matches);
		if (request.remove)
		{
			if (profile == candidateAsset.attachmentProfiles.end())
			{
				result.message = "Attachment profile does not exist";
				return result;
			}
			candidateAsset.attachmentProfiles.erase(profile);
		}
		else
		{
			if (request.localTransform.space != RuntimeTransformSpace::Local)
			{
				result.message = "Attachment profile Transform must be authored in Local space";
				return result;
			}
			glm::mat4 localMatrix;
			if (!MakeMatrix(request.localTransform, localMatrix, result.message))
				return result;
			VansLocalTransform local;
			if (!VansLocalTransform::TryFromMatrix(localMatrix, local))
			{
				result.message = "Attachment profile cannot be represented as Local TRS without shear";
				return result;
			}
			if (profile == candidateAsset.attachmentProfiles.end())
			{
				VansGraphics::VansRigAttachmentProfileDefinition definition;
				definition.modelGuid = request.modelGuid;
				definition.parentKind = request.parentKind == RuntimeParentKind::Bone
					? VansGraphics::VansRigAttachmentParentKind::Bone
					: VansGraphics::VansRigAttachmentParentKind::Socket;
				definition.anchorGuid = request.anchorGuid;
				candidateAsset.attachmentProfiles.push_back(std::move(definition));
				profile = std::prev(candidateAsset.attachmentProfiles.end());
			}
			profile->positionLocal = local.position;
			profile->rotationLocal = local.rotation;
			profile->scaleLocal = local.scale;
		}
		VansGraphics::VansCompiledAnimationRig candidateRig;
		if (!VansGraphics::VansAnimationRigCompiler::Compile(
			candidateAsset, skeleton, candidateRig, result.message)
			|| !controller.ReplaceAnimationRig(std::move(candidateRig), result.message))
		{
			result.usingLastGoodRig = state.overrideActive;
			return result;
		}
		state.workingAsset = std::move(candidateAsset);
		state.revision++;
		state.overrideActive = true;
		state.dirty = true;
		result.success = true;
		result.acceptedRevision = state.revision;
		result.message = request.remove
			? "Animation Rig attachment profile removed"
			: "Animation Rig attachment profile updated";
		return result;
	}

	AnimationPreviewSavePreparation AnimationPreviewRigAuthoringService::PrepareSave(
		AnimationPreviewWriteToken writeToken,
		std::uint64_t expectedRevision,
		const VansGraphics::VansAnimationController& controller)
	{
		AnimationPreviewSavePreparation result;
		auto found = m_Impl->sessions.find(writeToken.sessionId);
		if (found == m_Impl->sessions.end() || !Matches(writeToken, found->second))
		{
			result.message = "Animation preview Rig session is unavailable";
			return result;
		}
		auto& state = found->second;
		if (expectedRevision != state.revision)
		{
			result.message = "Animation Rig save revision does not match the preview";
			return result;
		}
		const auto* compiledRig = controller.GetAnimationRig();
		if (!compiledRig || controller.GetAnimationRigAssetGuid() != state.rigAssetGuid)
		{
			result.message = "Animation Rig save target is unavailable";
			return result;
		}
		if (!GetWorkingCanonicalJson(writeToken.sessionId, result.canonicalRigJson, result.message))
			return result;
		result.rigAssetPath = state.rigAssetPath;
		result.rigDirty = state.dirty;
		result.commit = [&state, baseline = *compiledRig,
			savedDefinition = nlohmann::json::parse(result.canonicalRigJson)]() mutable
		{
			state.originalCompiledRig = std::move(baseline);
			state.savedDefinition = std::move(savedDefinition);
			state.overrideActive = false;
			state.dirty = false;
		};
		return result;
	}

	bool AnimationPreviewRigAuthoringService::EndSession(
		AnimationPreviewSessionId sessionId,
		std::string& error)
	{
		error.clear();
		auto found = m_Impl->sessions.find(sessionId);
		if (found == m_Impl->sessions.end())
			return true;
		m_Impl->sessions.erase(found);
		return true;
	}

	bool AnimationPreviewRigAuthoringService::EndSession(
		AnimationPreviewSessionId sessionId,
		VansGraphics::VansAnimationController& controller,
		std::string& error)
	{
		error.clear();
		auto found = m_Impl->sessions.find(sessionId);
		if (found == m_Impl->sessions.end())
			return true;
		bool success = true;
		if (found->second.overrideActive && found->second.originalCompiledRig)
			success = controller.ReplaceAnimationRig(
				*found->second.originalCompiledRig, error);
		m_Impl->sessions.erase(found);
		return success;
	}
}
