#pragma once

#include "../VansNode.h"
#include "VansAnimationTypes.h"
#include "VansAnimationController.h"
#include "VansLocalAnimator.h"
#include "../RuntimeCore/VansCharacterMotion.h"
#include "../RuntimeCore/VansRagdollPose.h"
#include "Retargeting/VansRetargetProcessor.h"
#include "../SceneRuntime/Transform/VansTransformStore.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace VansGraphics
{
	enum class VansAnimationEvaluationPurpose : std::uint8_t
	{
		Gameplay,
		EditorPreview
	};

	struct VansAnimationFrameContext
	{
		VansAnimationEvaluationPurpose purpose;
		float deltaTime;
		int retargetAuditRenderNodeCount = 0;
		int retargetAuditEnabledRenderNodeCount = 0;

		bool AllowsOwnerMotion() const
		{
			return purpose == VansAnimationEvaluationPurpose::Gameplay;
		}
	};

	struct VansAnimationNodeTransformBinding
	{
		std::string nodeName;
		std::string nodePath;
		uint32_t transformID = UINT32_MAX;
	};

	// Scene animation entity stored in VansScene::m_AnimationNodes.
	// A node owns CPU skeleton/pose state and sampled node transforms,
	// and delegates clip/state-machine playback to VansAnimationController.
	// RenderCore owns render associations and the Vulkan resources for this pose.
	class VansAnimationNode : public VansNode
	{
	public:
		// Construction
		VansAnimationNode(const std::string& name);
		~VansAnimationNode();

		void SetNodeTransformBindings(std::vector<VansAnimationNodeTransformBinding> bindings)
		{
			m_NodeTransformBindings = std::move(bindings);
		}
		bool NeedsRetargetPoseAudit() const
		{
			return m_RetargetDesc.debugDraw && !m_RetargetPoseAuditLogged;
		}

		// Skeleton
		void SetSkeleton(const Skeleton& skeleton);
		const Skeleton& GetSkeleton() const { return m_Skeleton; }
		const std::vector<VansAnimationTargetBinding>& GetTargetBindings() const { return m_TargetBindings; }
		void SetTargetBindings(std::vector<VansAnimationTargetBinding> bindings) { m_TargetBindings = std::move(bindings); }

		// Controller binding
		bool SetController(std::unique_ptr<VansAnimationController> controller);
		bool ExchangeController(
			std::unique_ptr<VansAnimationController> controller,
			std::unique_ptr<VansAnimationController>& previousController);
		VansAnimationController* GetController() const { return m_Controller.get(); }
		bool ConfigureLocalAnimators(std::vector<VansLocalAnimatorSetup> setups, std::string& error);
		VansLocalAnimatorSet& GetLocalAnimators() { return m_LocalAnimators; }
		const VansLocalAnimatorSet& GetLocalAnimators() const { return m_LocalAnimators; }
		void SetCharacterMotionSettings(const Vans::VansCharacterMotionSettings& settings)
		{
			m_CharacterMotionSettings = settings;
		}
		bool TryGetCharacterMotionSettings(Vans::VansCharacterMotionSettings& settings) const
		{
			if (!m_CharacterMotionSettings)
				return false;
			settings = *m_CharacterMotionSettings;
			return true;
		}
		VansSkeletonPoseView GetFinalPoseView() const
		{
			return m_Controller ? m_Controller->GetFinalPoseView(m_Skeleton)
				: VansSkeletonPoseView{};
		}
		bool SavePoseSnapshot(const std::string& name, const std::string& layerId = {});
		bool SaveActivePoseSnapshot(const std::string& name);
		VansAnimationController* ResolveSlotPlaybackController(const std::string& slotId);
		// 动作可在切换骨架图之前订阅 Clip；查询可见定义，不改变当前播放或移动所有者。
		const VansAnimationClip* FindClipByAlias(const std::string& alias) const;
		// Character motion is evaluated on the source controller for source-proxy
		// retargeting, while the target controller only post-processes the
		// retargeted pose. CCT motion must query the same controller that owns
		// Motion Matching or Root Motion; Root Motion 本身不依赖 Motion Matching。
		VansAnimationController* GetCharacterMotionController() const
		{
			return UsesRetargetSource()
				? m_SourceController.get()
				: m_Controller.get();
		}
		bool ConfigureRetargetSource(const Skeleton& sourceSkeleton,
		                             std::unique_ptr<VansAnimationController> sourceController,
		                             const VansRetargetRuntimeDesc& desc,
		                             std::string& error);
		bool IsRetargetEnabled() const { return m_RetargetEnabled; }
		bool UsesRetargetSource() const { return m_RetargetEnabled && m_SourceController && !m_TargetGraphSetActive; }
		const Skeleton& GetRetargetSourceSkeleton() const { return m_SourceSkeleton; }
		glm::mat4 GetRetargetSourceWorldTransform(const glm::mat4& ownerWorld) const;
		VansAnimationController* GetRetargetSourceController() { return m_SourceController.get(); }
		const VansAnimationController* GetRetargetSourceController() const { return m_SourceController.get(); }
		const VansRetargetRuntimeDesc& GetRetargetRuntimeDesc() const { return m_RetargetDesc; }
		bool ReplaceRetargetSourceController(std::unique_ptr<VansAnimationController> controller);
		bool ExchangeRetargetSourceController(
			std::unique_ptr<VansAnimationController> controller,
			std::unique_ptr<VansAnimationController>& previousController);

		// Playback control, delegated to the active controller.
		void Play(VansAnimationFrameContext context);
		void Play(const std::string& stateName,
			VansAnimationFrameContext context);
		void Pause();
		void Resume();
		void Stop();
		VansGraphSetSwitchResult SwitchGraphSet(const std::string& graphSetId);
		bool RestartLayer(const std::string& layerId);
		const std::string& GetActiveGraphSetId() const;
		const std::string& GetIncomingGraphSetId() const;
		bool IsGraphSetTransitioning() const;
		float GetGraphSetTransitionProgress() const;

		// State queries
		AnimationState GetState() const;
		float GetCurrentPlayTime() const;
		float GetDuration() const;
		float GetNormalizedTime() const;
		std::string GetCurrentStateName() const;
		std::string GetActiveStatePath() const;
		std::string GetPrimaryClipName() const;
		float GetSpeed() const;

		const VansAnimationFrameVector<VansAnimationEventSample>& GetSampledEvents() const;
		VansAnimationEventPublicationRange ClaimSampledEventPublicationRange();

		// Root motion
		void EnableRootMotion(bool enable);
		bool IsRootMotionEnabled() const;
		void SetTransformID(uint32_t transformID);
		uint32_t GetTransformID() const { return m_TransformID; }
		Vans::VansRagdollKey GetRagdollKey() const;
		bool BuildRagdollSkeletonBinding(
			Vans::VansRagdollSkeletonBinding& binding) const;
		bool GetRagdollPoseView(Vans::VansRagdollPoseView& pose) const;
		bool ApplyRagdollPose(const Vans::VansRagdollPose& pose);
		void SetRootBone(const std::string& boneName);
		glm::vec3 GetRootMotionDelta() const;
		glm::quat GetRootRotationDelta() const;
		bool HasRootMotionDelta() const;

		// Bone overrides for IK/procedural animation.
		void SetBoneLocalTransform(const std::string& boneName, const glm::mat4& transform);
		bool TryGetBoneLocalTransform(const std::string& boneName, glm::mat4& transform) const;
		bool TryGetCurrentBoneLocalTransform(const std::string& boneName, glm::mat4& transform) const;
		void ClearBoneOverride(const std::string& boneName);

		// Per-frame update, called by VansScene.
		void Update(const VansAnimationFrameContext& context);
		void PrepareAnimationFrame(const VansAnimationFrameContext& context);
		bool CanPreparePoseInWorker() const;
		void PreparePoseInWorker(float deltaTime, const glm::mat4& ownerWorld);
		void GatherAnimationWorldQueries();
		void ResolveAnimationWorldQueries(const std::vector<VansWorldQueryResult>& results);
		bool HasAnimationWorldQueries() const;
		const std::vector<VansWorldQueryRequest>& GetAnimationWorldQueries() const;
		// 在 CCT 提交阶段提前评估动画，使所有 Graph（包括非 Motion Matching
		// Graph）的 Root Motion 都能在同一帧进入碰撞结算。提前评估的帧不会在
		// 常规动画阶段重复推进，也不会绕过 CCT 直接修改 Transform。
		void PrepareCharacterMotionFrame(
			float deltaTime, const Vans::VansCharacterTrajectory& trajectory);

		// Accessors
		std::string GetName() const { return m_Name; }
		const BoneMatricesSSBO& GetBoneSSBO() const;

		// .vanimator file path for editor/runtime diagnostics.
		void SetAnimatorAssetGuid(std::string guid) { m_AnimatorAssetGuid = std::move(guid); }
		const std::string& GetAnimatorAssetGuid() const { return m_AnimatorAssetGuid; }

	private:
		std::string m_Name;

		// Target skeleton driven by this node.
		Skeleton m_Skeleton;

		// Target and optional source-proxy controllers share the node lifetime.
		std::unique_ptr<VansAnimationController> m_Controller;
		VansLocalAnimatorSet m_LocalAnimators;
		std::optional<Vans::VansCharacterMotionSettings> m_CharacterMotionSettings;
		Skeleton m_SourceSkeleton;
		std::unique_ptr<VansAnimationController> m_SourceController;
		VansRetargetRuntimeDesc m_RetargetDesc;
		VansRetargetProcessor m_RetargetProcessor;
		bool m_RetargetEnabled = false;
		bool m_TargetGraphSetActive = false;
		std::string m_TargetSlotPlaybackId;
		std::size_t m_ForwardedTargetEventCount = 0;
		bool m_TargetOverlayEventsPrepared = false;
		bool m_RetargetPoseAuditLogged = false;
		int m_LastRetargetSourceMMSwitchCount = -1;
		std::string m_LastRetargetSourceMMActiveClip;
		std::string m_LastRetargetSourceMMSelectedClip;

		// .vanimator file path
		std::string m_AnimatorAssetGuid;

		// Root motion application
		std::vector<VansAnimationTargetBinding> m_TargetBindings;
		uint32_t m_TransformID           = 0;
		bool     m_HasTransformID        = false;
		bool     m_CharacterMotionFramePrepared = false;
		bool     m_CharacterMotionPoseDeferred = false;
		bool     m_CharacterMotionPreparedOnSource = false;

		// Bone overrides
		std::unordered_map<std::string, glm::mat4> m_BoneOverrides;

		std::vector<VansAnimationNodeTransformBinding> m_NodeTransformBindings;

		// CPU-side fallback bone matrix storage used when no controller exists.
		BoneMatricesSSBO m_BoneMatricesSSBO;

		// Internal helpers
		void ApplyRootMotionToTransform(const glm::vec3& deltaPos, const glm::quat& deltaRot);
		void ApplySampledNodeTransforms();
		void SyncRetargetParameters();
		void ForwardTargetOverlayEvents();
	};

}  // namespace VansGraphics
