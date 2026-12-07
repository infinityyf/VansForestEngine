#pragma once

#include "EngineIds.h"
#include "EditorMathDTOs.h"
#include "RuntimeTransformDTOs.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Vans::EditorAPI
{
	struct AnimationAssetBindingSnapshot
	{
		bool available = false;
		std::string animatorAssetPath;
		std::string runtimeNodeName;
	};

	struct SkeletonDebugBoneSnapshot
	{
		std::string guid;
		std::string name;
		std::string canonicalPath;
		int parentIndex = -1;
		RuntimeTransformSnapshot localTransform;
		RuntimeTransformSnapshot worldTransform;
		Vec3 worldPosition;
	};

	struct SkeletonDebugSocketSnapshot
	{
		std::string guid;
		std::string name;
		std::string boneGuid;
		int parentBoneIndex = -1;
		RuntimeTransformSnapshot localTransform;
		RuntimeTransformSnapshot worldTransform;
	};

	struct SkeletonDebugRigSnapshot
	{
		std::string nodeName;
		std::string entityGuid;
		std::string animationComponentGuid;
		std::string skeletonGuid;
		std::uint64_t skeletonSignature = 0;
		std::uint64_t poseRevision = 0;
		std::string role;
		std::string currentState;
		std::string activeClip;
		std::string selectedClip;
		float currentTime = 0.0f;
		float normalizedTime = 0.0f;
		bool playing = false;
		bool retargetSource = false;
		std::vector<SkeletonDebugBoneSnapshot> bones;
		std::vector<SkeletonDebugSocketSnapshot> sockets;
	};

	struct SkeletonDebugSnapshot
	{
		bool available = false;
		std::vector<SkeletonDebugRigSnapshot> rigs;
	};

	// Formal editor projection of runtime-owned target skeleton topology.  This
	// intentionally excludes animated transforms so a collapsed Hierarchy never
	// requests or copies a full pose.
	struct SceneSkeletonHierarchyBone
	{
		std::string guid;
		std::string name;
		std::string canonicalPath;
		int parentIndex = -1;
	};

	struct SceneSkeletonHierarchySocket
	{
		std::string guid;
		std::string name;
		std::string boneGuid;
		int parentBoneIndex = -1;
	};

	struct SceneSkeletonHierarchyRig
	{
		std::string nodeName;
		std::string entityGuid;
		std::string animationComponentGuid;
		std::string skeletonGuid;
		std::uint64_t skeletonSignature = 0;
		std::vector<SceneSkeletonHierarchyBone> bones;
		std::vector<SceneSkeletonHierarchySocket> sockets;
	};

	struct SceneSkeletonHierarchySnapshot
	{
		bool available = false;
		std::vector<SceneSkeletonHierarchyRig> rigs;
	};

	enum class SceneSkeletonNodeKind
	{
		Bone,
		Socket
	};

	struct SceneSkeletonNodePoseRequest
	{
		std::string entityGuid;
		std::string animationComponentGuid;
		SceneSkeletonNodeKind kind = SceneSkeletonNodeKind::Bone;
		std::string anchorGuid;
	};

	// A targeted pose read for the one Bone/Socket selected in Inspector.
	struct SceneSkeletonNodePoseSnapshot
	{
		bool available = false;
		SceneSkeletonNodeKind kind = SceneSkeletonNodeKind::Bone;
		std::string entityGuid;
		std::string animationComponentGuid;
		std::string skeletonGuid;
		std::uint64_t skeletonSignature = 0;
		std::uint64_t poseRevision = 0;
		std::string anchorGuid;
		std::string name;
		std::string canonicalPath;
		std::string boneGuid;
		RuntimeTransformSnapshot localTransform;
		RuntimeTransformSnapshot modelTransform;
		RuntimeTransformSnapshot worldTransform;
	};

	// Read-only bind-pose data for isolated animation authoring previews.  The
	// editor never receives a RenderCore or runtime Skeleton pointer.
	struct AssetSkeletonBoneSnapshot
	{
		std::string name;
		std::string guid;
		std::string canonicalPath;
		std::string authoringKey;
		int parentIndex = -1;
		Vec3 bindPosition;
	};

	struct AssetSkeletonSnapshot
	{
		bool available = false;
		std::string assetGuid;
		std::string sourcePath;
		std::string error;
		std::vector<AssetSkeletonBoneSnapshot> bones;
	};

	struct RetargetProfileCompileResult
	{
		bool success = false;
		std::size_t bindings = 0;
		std::string message;
	};

	enum class AnimationRigSolverKind { Limb, CCD, FABRIK, Aim };
	enum class AnimationRigJointLimitKind { Hinge, SwingTwist, Locked };
	enum class AnimationRigAttachmentParentKind { Bone, Socket };

	struct AnimationRigSocketDTO
	{
		std::string guid;
		std::string name;
		std::string boneGuid;
		Vec3 positionLocal;
		Vec4 rotationLocal{ 0.0f, 0.0f, 0.0f, 1.0f };
		Vec3 scaleLocal{ 1.0f, 1.0f, 1.0f };
	};

	struct AnimationRigAttachmentProfileDTO
	{
		std::string modelGuid;
		AnimationRigAttachmentParentKind parentKind =
			AnimationRigAttachmentParentKind::Socket;
		std::string anchorGuid;
		Vec3 positionLocal;
		Vec4 rotationLocal{ 0.0f, 0.0f, 0.0f, 1.0f };
		Vec3 scaleLocal{ 1.0f, 1.0f, 1.0f };
	};

	struct AnimationRigGoalDTO
	{
		std::string id;
		std::string effectorBone;
	};

	struct AnimationRigChainDTO
	{
		std::string id;
		AnimationRigSolverKind solver = AnimationRigSolverKind::Limb;
		std::vector<std::string> bones;
		std::string goal;
		Vec3 poleAxisLocal{ 0.0f, 0.0f, 1.0f };
		float softReachStartRatio = 0.97f;
		float maxStretchScale = 1.0f;
		std::vector<float> weights;
		std::vector<float> solveWeights;
		float maxStepDegrees = 180.0f;
		Vec3 forwardAxisLocal{ 0.0f, 0.0f, 1.0f };
		Vec3 upAxisLocal{ 0.0f, 1.0f, 0.0f };
	};

	struct AnimationRigJointLimitDTO
	{
		std::string bone;
		AnimationRigJointLimitKind kind = AnimationRigJointLimitKind::Hinge;
		Vec3 axisLocal{ 1.0f, 0.0f, 0.0f };
		Vec3 swingReferenceAxisLocal{ 0.0f, 0.0f, 1.0f };
		float minDegrees = -180.0f;
		float maxDegrees = 180.0f;
		Vec2 swingLimitDegrees{ 180.0f, 180.0f };
	};

	struct AnimationRigRotationRecipientDTO
	{
		std::string bone;
		float fraction = 0.5f;
	};

	struct AnimationRigRotationDistributionDTO
	{
		std::string id;
		std::string goal;
		std::string baseBone;
		float baseFraction = 0.0f;
		std::vector<AnimationRigRotationRecipientDTO> recipients;
	};

	struct AnimationRigSoleSampleDTO
	{
		std::string id;
		Vec3 positionLocal;
	};

	struct AnimationRigContactDTO
	{
		std::string id;
		std::string chain;
		std::string footBone;
		std::string ballBone;
		Vec3 soleForwardLocal{ 0.0f, 0.0f, 1.0f };
		Vec3 soleNormalLocal{ 0.0f, 1.0f, 0.0f };
		std::vector<AnimationRigSoleSampleDTO> soleSamplesLocal;
		Vec3 heelPivotLocal;
		Vec3 ballPivotLocal;
		Vec3 anklePivotLocal;
		float sweepRadius = 0.035f;
	};

	struct AnimationRigVirtualBoneDTO
	{
		std::string name;
		std::string sourceBone;
		std::string targetBone;
	};

	struct AnimationRigSplineChainDTO
	{
		std::string id;
		std::vector<std::string> bones;
		Vec3 rootUpAxisLocal{0, 1, 0};
	};

	struct AnimationRigDocumentDTO
	{
		std::string name;
		std::string skeletonGuid;
		Vec3 modelForward{ 0.0f, 0.0f, 1.0f };
		Vec3 modelUp{ 0.0f, 1.0f, 0.0f };
		std::vector<std::pair<std::string, std::string>> semanticBones;
		std::vector<AnimationRigSocketDTO> sockets;
		std::vector<AnimationRigAttachmentProfileDTO> attachmentProfiles;
		std::vector<AnimationRigGoalDTO> goals;
		std::vector<AnimationRigChainDTO> chains;
		std::vector<AnimationRigSplineChainDTO> splineChains;
		std::vector<AnimationRigJointLimitDTO> jointLimits;
		std::vector<AnimationRigRotationDistributionDTO> rotationDistributions;
		std::vector<AnimationRigContactDTO> contacts;
		std::vector<AnimationRigVirtualBoneDTO> virtualBones;
	};

	struct AnimationRigDocumentDecodeResult
	{
		bool success = false;
		AnimationRigDocumentDTO document;
		std::string message;
	};

	struct AnimationRigDocumentEncodeResult
	{
		bool success = false;
		std::string canonicalJson;
		std::string message;
	};

	struct AnimationRigCompileResult
	{
		bool success = false;
		std::size_t bones = 0;
		std::size_t virtualBones = 0;
		std::size_t chains = 0;
		std::size_t sockets = 0;
		std::string skeletonName;
		std::string message;
	};

	using AnimationPreviewSessionId = std::uint64_t;
	enum class AnimationPreviewTargetKind
	{
		IsolatedModel,
		SceneAnimationComponent
	};

	struct AnimationPreviewCreateRequest
	{
		AnimationPreviewTargetKind targetKind = AnimationPreviewTargetKind::IsolatedModel;
		std::string previewModelGuid;
		// Scene preview always runs the explicitly selected Animator. The target
		// Animation Component supplies its Skeleton, target Animation Rig/Socket
		// context, and Retarget chain.
		std::string animatorAssetGuid;
		std::string entityGuid;
		std::string animationComponentGuid;
	};

	struct AnimationPreviewCreateResult
	{
		bool success = false;
		AnimationPreviewSessionId sessionId = 0;
		std::string message;
		std::string retargetTargetAnimatorGuid;
	};

	// Immutable current authoring snapshot. canonicalJson is produced by the
	// strict VansAnimatorIO codec; the API never rereads the source file.
	struct AnimationPreviewDefinitionUpdate
	{
		AnimationPreviewSessionId sessionId = 0;
		std::uint64_t revision = 0;
		std::string canonicalJson;
		// 重定向目标的作者定义。未提供时保留场景目标正在使用的后处理图。
		std::optional<std::string> targetAnimatorCanonicalJson;
	};

	struct AnimationPreviewUpdateResult
	{
		bool success = false;
		std::uint64_t acceptedRevision = 0;
		std::uint64_t displayedRevision = 0;
		bool usingLastGoodDefinition = false;
		std::string message;
	};

	struct AnimationPreviewPlaybackRequest
	{
		AnimationPreviewSessionId sessionId = 0;
		bool playing = true;
		float speed = 1.0f;
		bool seek = false;
		float seekSeconds = 0.0f;
		enum class RootMotionMode { InPlace, VisualOffset, TrailOnly };
		RootMotionMode rootMotionMode = RootMotionMode::InPlace;
	};

	enum class AnimationPreviewParameterType { Float, Bool, Int, Trigger, Vector3, Quaternion };
	struct AnimationPreviewParameterValue
	{
		AnimationPreviewSessionId sessionId = 0;
		std::string name;
		AnimationPreviewParameterType type = AnimationPreviewParameterType::Float;
		float floatValue = 0.0f;
		bool boolValue = false;
		int intValue = 0;
		Vec3 vectorValue;
		Vec4 quaternionValue = { 0.0f, 0.0f, 0.0f, 1.0f };
	};

	struct AnimationPreviewSlotRequest
	{
		AnimationPreviewSessionId sessionId = 0;
		std::string slotId;
		std::string clipName;
		float playRate = 1.0f;
		int loopCount = 1;
		int priority = 0;
	};

	struct AnimationPreviewGraphSetRequest
	{
		AnimationPreviewSessionId sessionId = 0;
		std::string graphSetId;
	};

	struct AnimationPreviewLayerSnapshot
	{
		std::string id;
		std::string name;
		std::string state;
		std::string clip;
		float weight = 0.0f;
		float normalizedTime = 0.0f;
		bool enabled = false;
		bool overlay = false;
		bool additive = false;
		float evaluationMilliseconds = 0.0f;
		std::vector<float> boneWeights;
	};

	struct AnimationPreviewBoneSnapshot
	{
		std::string guid;
		std::string name;
		int parentIndex = -1;
		Vec3 position;
		int dominantLayerIndex = 0;
		float dominantLayerWeight = 0.0f;
	};

	struct AnimationPreviewSocketSnapshot
	{
		std::string guid;
		std::string name;
		std::string boneGuid;
		int parentBoneIndex = -1;
		RuntimeTransformSnapshot localTransform;
		RuntimeTransformSnapshot modelTransform;
		RuntimeTransformSnapshot worldTransform;
		std::size_t attachmentCount = 0;
	};

	enum class AnimationPreviewAttachmentSourceKind { SceneEntity, TransientModel };

	struct AnimationPreviewAttachmentSnapshot
	{
		std::uint64_t previewAttachmentId = 0;
		AnimationPreviewAttachmentSourceKind sourceKind =
			AnimationPreviewAttachmentSourceKind::SceneEntity;
		std::string name;
		std::string entityGuid;
		std::string modelGuid;
		RuntimeParentReference parent;
		RuntimeTransformSnapshot localTransform;
		RuntimeTransformSnapshot worldTransform;
		RuntimeReparentTransformPolicy currentReparentPolicy =
			RuntimeReparentTransformPolicy::KeepLocal;
		bool editable = false;
		bool dirty = false;
		bool temporary = false;
	};

	struct AnimationPreviewAttachmentProfileSnapshot
	{
		std::string modelGuid;
		RuntimeParentKind parentKind = RuntimeParentKind::Socket;
		std::string anchorGuid;
		RuntimeTransformSnapshot localTransform;
	};

	struct AnimationTargetBindingDTO
	{
		std::string id;
		std::string targetEntityGuid;
		std::string diagnostic;
	};
	struct AnimationPreviewTargetBindingsRequest
	{
		AnimationPreviewSessionId sessionId = 0;
		std::uint64_t expectedRevision = 0;
		std::vector<AnimationTargetBindingDTO> bindings;
	};
	struct AnimationPreviewSceneAdoptRequest
	{
		AnimationPreviewSessionId sessionId = 0;
		std::uint64_t expectedAttachmentRevision = 0;
		std::vector<std::string> savedTransformEntities;
	};
	struct AnimationPreviewRigSnapshot
	{
		bool available = false;
		AnimationPreviewSessionId sessionId = 0;
		std::uint64_t sceneContentRevision = 0;
		std::uint64_t rigRevision = 0;
		bool rigDirty = false;
		std::uint64_t attachmentRevision = 0;
		std::string entityGuid;
		std::string animationComponentGuid;
		std::string targetSkeletonGuid;
		std::string rigAssetGuid;
		std::string rigAssetPath;
		bool retargetEnabled = false;
		std::string retargetProfilePath;
		std::string retargetSourceModelPath;
		std::string retargetSourceAnimatorPath;
		std::vector<AnimationPreviewSocketSnapshot> sockets;
		std::vector<AnimationPreviewAttachmentProfileSnapshot> attachmentProfiles;
		std::vector<AnimationPreviewAttachmentSnapshot> attachments;
		std::vector<AnimationTargetBindingDTO> targetBindings;
		std::vector<std::string> constraintDiagnostics;
		std::uint64_t bindingRevision = 0;
		std::string diagnostic;
	};

	struct AnimationPreviewRigDefinitionRequest
	{
		AnimationPreviewSessionId sessionId = 0;
		std::uint64_t expectedRigRevision = 0;
		AnimationRigDocumentDTO document;
	};
	struct AnimationPreviewRigSocketTransformRequest
	{
		AnimationPreviewSessionId sessionId = 0;
		std::uint64_t expectedRigRevision = 0;
		std::string socketGuid;
		RuntimeTransformSpace space = RuntimeTransformSpace::Local;
		RuntimeTransformSnapshot transform;
	};

	struct AnimationPreviewRigEditResult
	{
		bool success = false;
		std::uint64_t acceptedRevision = 0;
		bool usingLastGoodRig = false;
		std::string message;
	};

	struct AnimationPreviewRigAttachmentProfileRequest
	{
		AnimationPreviewSessionId sessionId = 0;
		std::uint64_t expectedRigRevision = 0;
		std::string modelGuid;
		RuntimeParentKind parentKind = RuntimeParentKind::None;
		std::string anchorGuid;
		RuntimeTransformSnapshot localTransform;
		bool remove = false;
	};

	struct AnimationPreviewAttachmentTransformRequest
	{
		AnimationPreviewSessionId sessionId = 0;
		std::uint64_t expectedAttachmentRevision = 0;
		std::string entityGuid;
		RuntimeTransformSpace space = RuntimeTransformSpace::Local;
		RuntimeTransformSnapshot transform;
	};

	struct AnimationPreviewAttachmentBindingRequest
	{
		AnimationPreviewSessionId sessionId = 0;
		std::uint64_t expectedAttachmentRevision = 0;
		std::string entityGuid;
		RuntimeParentReference parent;
		RuntimeReparentTransformPolicy transformPolicy =
			RuntimeReparentTransformPolicy::KeepLocal;
	};

	struct AnimationPreviewAttachmentEditResult
	{
		bool success = false;
		std::uint64_t acceptedRevision = 0;
		RuntimeTransformSnapshot localTransform;
		std::string message;
	};

	struct AnimationPreviewSceneEntitySnapshot
	{
		std::string entityGuid;
		std::string name;
		std::string modelGuid;
		bool active = true;
	};

	struct AnimationPreviewSaveRequest
	{
		AnimationPreviewSessionId sessionId = 0;
		std::uint64_t expectedRigRevision = 0;
		std::optional<AnimationPreviewSceneAdoptRequest> scene;
	};

	struct AnimationPreviewSavePreparation
	{
		bool rigDirty = false;
		std::string rigAssetPath;
		std::string canonicalRigJson;
		std::string message;
		// Consumed synchronously by the save owner after adopting the written documents.
		std::function<void()> commit;
	};

	struct AnimationPreviewEventSnapshot
	{
		std::string name;
		float time = 0.0f;
		std::string payload;
	};

	struct AnimationPreviewCurveSnapshot
	{
		std::string name;
		float value = 0.0f;
	};

	struct AnimationPreviewSlotSnapshot
	{
		std::uint64_t handle = 0;
		std::string slotId;
		std::string clipName;
		std::string tag;
		std::string state;
		float playbackTime = 0.0f;
		float weight = 0.0f;
	};

	struct AnimationPreviewSlotEventSnapshot
	{
		std::uint64_t handle = 0;
		std::string slotId;
		std::string clipName;
		std::string type;
	};

	struct AnimationPreviewSnapshot
	{
		bool available = false;
		bool compiled = false;
		bool playing = false;
		bool sceneTarget = false;
		bool seekSupported = true;
		std::string seekUnavailableReason;
		std::string entityGuid;
		std::string animationComponentGuid;
		bool usingLastGoodDefinition = false;
		std::uint64_t requestedRevision = 0;
		std::uint64_t displayedRevision = 0;
		float currentTime = 0.0f;
		float duration = 0.0f;
		float normalizedTime = 0.0f;
		std::string activeGraphSetId;
		std::string incomingGraphSetId;
		float graphSetTransitionProgress = 1.0f;
		float speed = 1.0f;
		float lastUpdateMilliseconds = 0.0f;
		std::uint64_t frameScratchAllocations = 0;
		std::uint64_t frameScratchAllocatedBytes = 0;
		EditorTextureHandle modelTexture = nullptr;
		bool modelRendered = false;
		std::uint32_t modelTextureWidth = 0;
		std::uint32_t modelTextureHeight = 0;
		Vec3 modelCenter;
		float modelRadius = 1.0f;
		std::uint64_t modelVertexCount = 0;
		std::uint64_t modelTriangleCount = 0;
		float modelRenderMilliseconds = 0.0f;
		Vec3 rootMotionDelta;
		Vec3 rootMotionPosition;
		bool syncValid = false;
		std::uint64_t syncMarkerId = 0;
		std::uint64_t syncNextMarkerId = 0;
		float syncPhase = 0.0f;
		std::string diagnostic;
		std::vector<Vec3> rootMotionTrail;
		std::vector<AnimationPreviewBoneSnapshot> bones;
		std::vector<AnimationPreviewSocketSnapshot> sockets;
		std::vector<AnimationPreviewLayerSnapshot> layers;
		std::vector<AnimationPreviewEventSnapshot> events;
		std::vector<AnimationPreviewCurveSnapshot> curves;
		std::vector<AnimationPreviewSlotSnapshot> slots;
		std::vector<AnimationPreviewSlotEventSnapshot> slotEvents;
	};

}
