#include "VansMotionMatching.h"
#include "VansMotionMatchingInternal.h"
#include "../VansAnimationSampler.h"
#include "../VansPoseMath.h"
#include "../../Util/VansLog.h"

#include <../../GLM/gtc/matrix_transform.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <../../GLM/gtx/quaternion.hpp>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <limits>

using namespace VansGraphics;
using namespace VansGraphics::MotionMatchingDetail;

namespace
{
	constexpr float kLn2 = 0.6931471805599453f;

	enum class VansRootYawCorrectionOwner
	{
		None,
		TurnInPlace,
		Steering
	};

	glm::vec3 QuaternionLogVector(glm::quat rotation)
	{
		rotation = glm::normalize(rotation);
		if (rotation.w < 0.0f)
			rotation = -rotation;
		const float sinHalf = glm::length(glm::vec3(rotation.x, rotation.y, rotation.z));
		if (sinHalf <= kEpsilon)
			return glm::vec3(0.0f);
		const float angle = 2.0f * std::atan2(sinHalf, glm::clamp(rotation.w, -1.0f, 1.0f));
		return glm::vec3(rotation.x, rotation.y, rotation.z) * (angle / sinHalf);
	}

	glm::quat QuaternionExpVector(const glm::vec3& vector)
	{
		const float angle = glm::length(vector);
		if (angle <= kEpsilon)
			return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		return glm::angleAxis(angle, vector / angle);
	}

	void DecayCriticalSpring(glm::vec3& value, glm::vec3& velocity, float halfLife, float deltaTime)
	{
		if (deltaTime <= 0.0f)
			return;
		if (halfLife <= kEpsilon)
		{
			value = glm::vec3(0.0f);
			velocity = glm::vec3(0.0f);
			return;
		}
		const float damping = 4.0f * kLn2 / halfLife;
		const glm::vec3 initial = value;
		const glm::vec3 linear = velocity + initial * damping;
		const float decay = std::exp(-damping * deltaTime);
		value = (initial + linear * deltaTime) * decay;
		velocity = (velocity - linear * damping * deltaTime) * decay;
	}

	float ReadFloatParam(const std::unordered_map<std::string, AnimatorParameter>& parameters,
	                     const char* name,
	                     float fallback = 0.0f)
	{
		auto it = parameters.find(name);
		if (it == parameters.end() || it->second.type != AnimatorParamType::Float)
			return fallback;
		return it->second.floatVal;
	}

	float ReadFloatParam(const std::unordered_map<std::string, AnimatorParameter>& parameters,
	                     const std::string& name,
	                     float fallback = 0.0f)
	{
		return ReadFloatParam(parameters, name.c_str(), fallback);
	}

	int ReadIntParam(const std::unordered_map<std::string, AnimatorParameter>& parameters,
	                 const char* name,
	                 int fallback = 0)
	{
		auto it = parameters.find(name);
		if (it == parameters.end() || it->second.type != AnimatorParamType::Int)
			return fallback;
		return it->second.intVal;
	}

	int ReadIntParam(const std::unordered_map<std::string, AnimatorParameter>& parameters,
	                 const std::string& name,
	                 int fallback = 0)
	{
		return ReadIntParam(parameters, name.c_str(), fallback);
	}

	bool ReadBoolParam(const std::unordered_map<std::string, AnimatorParameter>& parameters,
	                   const char* name,
	                   bool fallback = false)
	{
		auto it = parameters.find(name);
		if (it == parameters.end())
			return fallback;
		if (it->second.type == AnimatorParamType::Bool)
			return it->second.boolVal;
		if (it->second.type == AnimatorParamType::Float)
			return it->second.floatVal > 0.5f;
		if (it->second.type == AnimatorParamType::Int)
			return it->second.intVal != 0;
		return fallback;
	}

	bool ReadBoolParam(const std::unordered_map<std::string, AnimatorParameter>& parameters,
	                   const std::string& name,
	                   bool fallback = false)
	{
		return ReadBoolParam(parameters, name.c_str(), fallback);
	}

	void InterpolateKeyframes(const std::vector<BoneKeyframe>& keyframes,
	                          float time,
	                          glm::vec3& outPos,
	                          glm::quat& outRot,
	                          glm::vec3& outScale)
	{
		if (keyframes.empty())
		{
			outPos = glm::vec3(0.0f);
			outRot = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
			outScale = glm::vec3(1.0f);
			return;
		}

		if (time <= keyframes.front().time || keyframes.size() == 1)
		{
			outPos = keyframes.front().position;
			outRot = keyframes.front().rotation;
			outScale = keyframes.front().scale;
			return;
		}

		if (time >= keyframes.back().time)
		{
			outPos = keyframes.back().position;
			outRot = keyframes.back().rotation;
			outScale = keyframes.back().scale;
			return;
		}

		int lo = 0;
		int hi = static_cast<int>(keyframes.size()) - 1;
		int next = hi;
		while (lo <= hi)
		{
			const int mid = (lo + hi) / 2;
			if (keyframes[mid].time <= time)
				lo = mid + 1;
			else
			{
				next = mid;
				hi = mid - 1;
			}
		}

		const int prev = (std::max)(0, next - 1);
		const BoneKeyframe& a = keyframes[prev];
		const BoneKeyframe& b = keyframes[next];
		const float span = b.time - a.time;
		const float alpha = span > kEpsilon ? glm::clamp((time - a.time) / span, 0.0f, 1.0f) : 0.0f;

		outPos = glm::mix(a.position, b.position, alpha);
		outRot = glm::normalize(glm::slerp(a.rotation, b.rotation, alpha));
		outScale = glm::mix(a.scale, b.scale, alpha);
	}

}

void VansMotionMatchingRuntime::Configure(const MotionMatchingSettings& settings)
{
	m_Settings = settings;
	m_RootMotionSteering.Configure(settings.steering);
	m_TurnInPlaceWarping.Configure(settings.turnInPlaceWarping);
	m_RootMotionReconciler.Configure(settings.rootMotionReconciliation);
	float effectiveTurnRootRotationWeight = 0.0f;
	if (settings.motionModel.driveMode == Vans::VansLocomotionDriveMode::RootMotion)
		effectiveTurnRootRotationWeight = settings.motionModel.rootRotationWeight;
	else if (settings.motionModel.driveMode == Vans::VansLocomotionDriveMode::Hybrid)
	{
		effectiveTurnRootRotationWeight =
			settings.motionModel.transitionRootMotionWeight *
			settings.motionModel.rootRotationWeight;
	}
	m_TurnWarpRootRotationAuthoritative =
		effectiveTurnRootRotationWeight >= 0.999f;
	MarkDatabaseDirty();
	m_DebugData.enabled = settings.enabled;
}

void VansMotionMatchingRuntime::MarkDatabaseDirty()
{
	m_DatabaseDirty = true;
	m_DatabaseReady = false;
	m_DebugData.databaseReady = false;
	m_PreviousQueryModelPose.clear();
	m_LastOutputLocalPose.clear();
	m_PreviousOutputLocalPose.clear();
	m_InertialState.clear();
	m_Blending = false;
	m_CurrentLeftFootVelocity = glm::vec3(0.0f);
	m_CurrentRightFootVelocity = glm::vec3(0.0f);
	m_CurrentPelvisVelocity = glm::vec3(0.0f);
	m_HasQueryVelocity = false;
	m_HasLastSearchContext = false;
	m_LastPivotRequested = false;
	m_LastFacingTurnRequested = false;
	m_LastFacingTurnDirectionSign = 0;
	m_CurrentPlaybackRate = 1.0f;
	m_CurrentTrajectoryVelocityRoot = glm::vec3(0.0f);
	m_LeftFootPlantWeight = 0.0f;
	m_RightFootPlantWeight = 0.0f;
	m_LeftContactOffset = 0.0f;
	m_RightContactOffset = 0.0f;
	m_ContactTransitionActive = false;
	m_PrefersRootMotionThisFrame = false;
	m_QueryIntentSpeed01 = 0.0f;
	m_QueryIntentDirection = 0.0f;
	m_QueryDesiredVelocityRoot = glm::vec3(0.0f);
	m_QueryFacingDeltaDegrees = 0.0f;
	m_PivotRequested = false;
	m_PivotDatabaseAvailable = false;
	m_UrgentDirectionChange = false;
	m_RequestedMoveState = 0;
	m_EffectiveMoveState = 0;
	m_DirectionalStateFallback = false;
	m_FacingTurnRequested = false;
	m_FacingTurnDirectionSign = 0;
	m_RootMotionSteering.Reset();
	m_TurnInPlaceWarping.Reset();
	m_RootMotionReconciler.Reset();
	m_TurnYawProfiles.clear();
	m_ClipTurnYawProfileIndices.clear();
	m_ActiveDatabaseIndices.clear();
}

float VansMotionMatchingRuntime::ReadSpeedParam(const std::unordered_map<std::string, AnimatorParameter>& parameters) const
{
	return ReadFloatParam(parameters, m_Settings.parameters.speed, 0.0f);
}

float VansMotionMatchingRuntime::ReadDirectionParam(const std::unordered_map<std::string, AnimatorParameter>& parameters) const
{
	return ReadFloatParam(parameters, m_Settings.parameters.direction, 0.0f);
}

bool VansMotionMatchingRuntime::ReadCrouchingParam(const std::unordered_map<std::string, AnimatorParameter>& parameters) const
{
	return ReadFloatParam(parameters, m_Settings.parameters.crouching, 0.0f) > 0.5f ||
	       ReadBoolParam(parameters, m_Settings.parameters.crouching, false);
}

bool VansMotionMatchingRuntime::ReadAirborneParam(const std::unordered_map<std::string, AnimatorParameter>& parameters) const
{
	return ReadFloatParam(parameters, m_Settings.parameters.airborne, 0.0f) > 0.5f ||
	       ReadBoolParam(parameters, m_Settings.parameters.airborne, false);
}

int VansMotionMatchingRuntime::ReadMoveStateParam(const std::unordered_map<std::string, AnimatorParameter>& parameters) const
{
	return ReadIntParam(parameters, m_Settings.parameters.moveState, m_Settings.states.idleState);
}

void VansMotionMatchingRuntime::SamplePose(const VansAnimationClip& clip,
                                           float time,
                                           const Skeleton& skeleton,
	                                           std::vector<VansBoneTransform>& outLocalPose) const
{
	const uint32_t boneCount = static_cast<uint32_t>(skeleton.bones.size());
	outLocalPose.resize(boneCount);
	for (uint32_t b = 0; b < boneCount; ++b)
	{
		if (b >= clip.boneKeyframes.size() || clip.boneKeyframes[b].empty())
		{
			if (!VansPoseMath::TryDecompose(
				skeleton.bones[b].localTransform, outLocalPose[b]))
				outLocalPose[b] = {};
			continue;
		}

		InterpolateKeyframes(
			clip.boneKeyframes[b], time,
			outLocalPose[b].translation,
			outLocalPose[b].rotation,
			outLocalPose[b].scale);
	}
}

bool VansMotionMatchingRuntime::BuildModelSpacePose(const std::vector<VansBoneTransform>& localPose,
                                                    const Skeleton& skeleton,
                                                    std::vector<glm::mat4>& outModelTransforms) const
{
	std::string error;
	if (!VansPoseMath::BuildModelTransforms(
		localPose, skeleton, outModelTransforms, &error))
	{
		VANS_LOG_WARN("[MotionMatching] Pose hierarchy rejected: " << error);
		return false;
	}
	return true;
}

glm::vec3 VansMotionMatchingRuntime::TransformPointToRootSpace(const glm::mat4& rootModel, const glm::vec3& point) const
{
	return glm::vec3(glm::inverse(rootModel) * glm::vec4(point, 1.0f));
}

glm::vec3 VansMotionMatchingRuntime::TransformVectorToRootSpace(const glm::mat4& rootModel, const glm::vec3& vector) const
{
	return glm::vec3(glm::inverse(rootModel) * glm::vec4(vector, 0.0f));
}

glm::vec3 VansMotionMatchingRuntime::ExtractRootForward(const glm::mat4& rootModel, const MotionMatchingResolvedRig& rig) const
{
	glm::vec3 forward = glm::vec3(rootModel * glm::vec4(rig.forwardAxis, 0.0f));
	forward.z = 0.0f;
	if (glm::length(glm::vec2(forward.x, forward.y)) <= kEpsilon)
		return glm::vec3(0.0f, 1.0f, 0.0f);
	return glm::normalize(forward);
}

glm::vec3 VansMotionMatchingRuntime::BuildDesiredVelocityRoot(
	const std::unordered_map<std::string, AnimatorParameter>& parameters,
	const MotionMatchingResolvedRig& rig) const
{
	const float speed01 = ReadSpeedParam(parameters);
	const float direction = ReadDirectionParam(parameters);
	const float desiredSpeed = speed01 * m_Settings.desiredSpeedScale;
	glm::vec3 forwardAxis = rig.forwardAxis;
	forwardAxis.z = 0.0f;
	if (glm::length(glm::vec2(forwardAxis.x, forwardAxis.y)) <= kEpsilon)
		forwardAxis = glm::vec3(0.0f, -1.0f, 0.0f);
	else
		forwardAxis = glm::normalize(forwardAxis);
	const glm::vec3 leftAxis(-forwardAxis.y, forwardAxis.x, 0.0f);
	return (leftAxis * std::sin(direction) + forwardAxis * std::cos(direction)) * desiredSpeed;
}

glm::vec3 VansMotionMatchingRuntime::BuildIntentDirectionRoot(
	const MotionMatchingResolvedRig& rig) const
{
	glm::vec3 forwardAxis = rig.forwardAxis;
	forwardAxis.z = 0.0f;
	if (glm::length(glm::vec2(forwardAxis.x, forwardAxis.y)) <= kEpsilon)
		forwardAxis = glm::vec3(0.0f, -1.0f, 0.0f);
	else
		forwardAxis = glm::normalize(forwardAxis);
	const glm::vec3 leftAxis(-forwardAxis.y, forwardAxis.x, 0.0f);
	return leftAxis * std::sin(m_QueryIntentDirection) +
		forwardAxis * std::cos(m_QueryIntentDirection);
}

float VansMotionMatchingRuntime::WrapClipTime(const VansAnimationClip& clip, float time) const
{
	if (clip.duration <= kEpsilon)
		return 0.0f;
	float wrapped = std::fmod(time, clip.duration);
	if (wrapped < 0.0f)
		wrapped += clip.duration;
	return wrapped;
}

float VansMotionMatchingRuntime::ResolveClipTime(const VansAnimationClip& clip, float time, bool loopLike) const
{
	if (loopLike)
		return WrapClipTime(clip, time);
	return glm::clamp(time, 0.0f, (std::max)(0.0f, clip.duration));
}

void VansMotionMatchingRuntime::WriteVec3(FeatureVector& feature, int& offset, const glm::vec3& value) const
{
	feature[offset++] = value.x;
	feature[offset++] = value.y;
	feature[offset++] = value.z;
}

bool VansMotionMatchingRuntime::SampleContactWeights(int sampleIndex,
	                                                  float time,
	                                                  float& outLeft,
	                                                  float& outRight) const
{
	outLeft = 0.0f;
	outRight = 0.0f;
	if (sampleIndex < 0 || sampleIndex >= static_cast<int>(m_Samples.size()))
		return false;
	const Sample& active = m_Samples[sampleIndex];
	const auto sampleIt = m_ClipSampleIndices.find(active.clipName);
	if (sampleIt == m_ClipSampleIndices.end() || sampleIt->second.empty())
		return false;

	const std::vector<int>& clipSamples = sampleIt->second;
	const float samplePosition = (std::max)(0.0f, time * m_Settings.sampleRate);
	const size_t lower = (std::min)(clipSamples.size() - 1,
		static_cast<size_t>(std::floor(samplePosition)));
	size_t upper = lower + 1;
	if (upper >= clipSamples.size())
		upper = active.loopLike ? 0 : lower;
	const float alpha = upper == lower ? 0.0f : samplePosition - std::floor(samplePosition);
	outLeft = glm::clamp(glm::mix(
		m_Samples[clipSamples[lower]].rawFeature[kContactBegin],
		m_Samples[clipSamples[upper]].rawFeature[kContactBegin], alpha), 0.0f, 1.0f);
	outRight = glm::clamp(glm::mix(
		m_Samples[clipSamples[lower]].rawFeature[kContactBegin + 1],
		m_Samples[clipSamples[upper]].rawFeature[kContactBegin + 1], alpha), 0.0f, 1.0f);
	return true;
}

void VansMotionMatchingRuntime::AdvanceContactWeights(float deltaTime,
	                                                   float targetLeft,
	                                                   float targetRight)
{
	if (m_ContactTransitionActive)
	{
		const float halfLife = (std::max)(m_Settings.inertializationHalfLife, 0.001f);
		const float decay = std::exp(-0.69314718056f * (std::max)(deltaTime, 0.0f) / halfLife);
		m_LeftContactOffset *= decay;
		m_RightContactOffset *= decay;
		if ((std::max)(std::abs(m_LeftContactOffset), std::abs(m_RightContactOffset)) < 0.001f)
		{
			m_LeftContactOffset = 0.0f;
			m_RightContactOffset = 0.0f;
			m_ContactTransitionActive = false;
		}
	}
	m_LeftFootPlantWeight = glm::clamp(targetLeft + m_LeftContactOffset, 0.0f, 1.0f);
	m_RightFootPlantWeight = glm::clamp(targetRight + m_RightContactOffset, 0.0f, 1.0f);
}

void VansMotionMatchingRuntime::BeginContactTransition(float sourceLeft,
	                                                    float sourceRight,
	                                                    float targetLeft,
	                                                    float targetRight)
{
	m_LeftContactOffset = glm::clamp(sourceLeft, 0.0f, 1.0f) - glm::clamp(targetLeft, 0.0f, 1.0f);
	m_RightContactOffset = glm::clamp(sourceRight, 0.0f, 1.0f) - glm::clamp(targetRight, 0.0f, 1.0f);
	m_ContactTransitionActive = std::abs(m_LeftContactOffset) > 0.001f ||
	                            std::abs(m_RightContactOffset) > 0.001f;
	m_LeftFootPlantWeight = glm::clamp(targetLeft + m_LeftContactOffset, 0.0f, 1.0f);
	m_RightFootPlantWeight = glm::clamp(targetRight + m_RightContactOffset, 0.0f, 1.0f);
}

void VansMotionMatchingRuntime::BeginInertialTransition(
	const std::vector<VansBoneTransform>& target,
	const std::vector<VansBoneTransform>& targetFuture,
	float velocityDeltaTime)
{
	if (target.empty() || targetFuture.size() != target.size() ||
	    m_LastOutputLocalPose.size() != target.size())
	{
		m_InertialState.clear();
		m_Blending = false;
		return;
	}

	const float invDt = velocityDeltaTime > kEpsilon ? 1.0f / velocityDeltaTime : 0.0f;
	const bool hasPrevious = m_PreviousOutputLocalPose.size() == target.size() && invDt > 0.0f;
	m_InertialState.assign(target.size(), InertialBoneState{});
	bool hasMeaningfulOffset = false;

	for (size_t i = 0; i < target.size(); ++i)
	{
		const VansBoneTransform& source = m_LastOutputLocalPose[i];
		const VansBoneTransform& previous = hasPrevious
			? m_PreviousOutputLocalPose[i] : source;
		const VansBoneTransform& targetPose = target[i];
		const VansBoneTransform& future = targetFuture[i];

		InertialBoneState& state = m_InertialState[i];
		state.positionOffset = source.translation - targetPose.translation;
		state.positionVelocity =
			(source.translation - previous.translation) * invDt
			- (future.translation - targetPose.translation) * invDt;
		state.rotationOffset = QuaternionLogVector(
			source.rotation * glm::conjugate(targetPose.rotation));
		const glm::vec3 sourceAngular = hasPrevious
			? QuaternionLogVector(
				source.rotation * glm::conjugate(previous.rotation)) * invDt
			: glm::vec3(0.0f);
		const glm::vec3 targetAngular = QuaternionLogVector(
			future.rotation * glm::conjugate(targetPose.rotation)) * invDt;
		state.angularVelocity = sourceAngular - targetAngular;
		hasMeaningfulOffset |= glm::dot(state.positionOffset, state.positionOffset) > 1e-8f ||
		                       glm::dot(state.rotationOffset, state.rotationOffset) > 1e-8f;
	}

	m_Blending = hasMeaningfulOffset && m_Settings.inertializationHalfLife > kEpsilon;
	m_BlendElapsed = 0.0f;
}

void VansMotionMatchingRuntime::ApplyInertialization(
	float deltaTime,
	const std::vector<VansBoneTransform>& target,
	std::vector<VansBoneTransform>& out)
{
	if (!m_Blending || m_InertialState.size() != target.size())
	{
		out = target;
		return;
	}

	out.resize(target.size());
	float maximumResidual = 0.0f;
	const float halfLife = (std::max)(m_Settings.inertializationHalfLife, kEpsilon);
	m_BlendElapsed += (std::max)(deltaTime, 0.0f);

	for (size_t i = 0; i < target.size(); ++i)
	{
		InertialBoneState& state = m_InertialState[i];
		DecayCriticalSpring(state.positionOffset, state.positionVelocity, halfLife, deltaTime);
		DecayCriticalSpring(state.rotationOffset, state.angularVelocity, halfLife, deltaTime);

		out[i].translation = target[i].translation + state.positionOffset;
		out[i].rotation = glm::normalize(
			QuaternionExpVector(state.rotationOffset) * target[i].rotation);
		out[i].scale = target[i].scale;
		maximumResidual = (std::max)(maximumResidual,
			glm::length(state.positionOffset) + glm::length(state.rotationOffset));
	}

	if (m_BlendElapsed >= (std::max)(m_Settings.inertializationMaxDuration, halfLife) ||
	    maximumResidual < 1e-4f)
	{
		m_Blending = false;
		m_InertialState.clear();
	}
}

bool VansMotionMatchingRuntime::Update(float deltaTime,
                                       const Skeleton& skeleton,
                                       const std::unordered_map<std::string, VansAnimationClip>& clips,
                                       const std::unordered_map<std::string, AnimatorParameter>& parameters,
	                                   const Vans::VansCharacterTrajectory* trajectory,
	                                   VansPosePayload& outPayload)
{
	m_DebugData.enabled = m_Settings.enabled;
	m_DebugData.usedThisFrame = false;
	m_DebugData.queryFacingDeltaDegrees = 0.0f;
	m_DebugData.currentFacingYawDegrees = 0.0f;
	m_DebugData.desiredFacingYawDegrees = 0.0f;
	m_DebugData.desiredFacingYawRateDegreesPerSecond = 0.0f;
	m_DebugData.facingTurnState = "Unavailable";
	m_DebugData.facingTurnGateReason = "MissingTrajectory";
	m_DebugData.facingTurnRequested = false;
	m_DebugData.facingTurnDirectionSign = 0;
	m_DebugData.facingTurnBucketDelta = 0;
	m_DebugData.steeringTargetFacingDeltaDegrees = 0.0f;
	m_DebugData.steeringAuthoredFacingDeltaDegrees = 0.0f;
	m_DebugData.steeringRequestedCorrectionDegrees = 0.0f;
	m_DebugData.steeringAppliedCorrectionDegrees = 0.0f;
	m_DebugData.steeringAppliedYawRateDegreesPerSecond = 0.0f;
	m_DebugData.steeringActive = false;
	m_DebugData.steeringLimited = false;
	m_DebugData.turnWarpActive = false;
	m_DebugData.turnWarpLimited = false;
	m_DebugData.turnWarpNeedsReplan = false;
	m_DebugData.turnWarpDisableReason = "Inactive";
	m_DebugData.turnWarpReplanReason.clear();
	m_DebugData.turnWarpTargetDeltaDegrees = 0.0f;
	m_DebugData.turnWarpAuthoredRemainingYawDegrees = 0.0f;
	m_DebugData.turnWarpScaleRatio = 1.0f;
	m_DebugData.turnWarpResidualDegrees = 0.0f;
	m_DebugData.turnWarpAppliedFrameCorrectionDegrees = 0.0f;
	m_DebugData.turnWarpAccumulatedAdditiveDegrees = 0.0f;
	m_DebugData.turnWarpEndpointCost = 0.0f;
	m_DebugData.turnWarpMotionEndTimeSeconds = 0.0f;
	m_DebugData.turnWarpProfileIndex = -1;
	m_DebugData.rootMotionReconciliationActive = false;
	m_DebugData.rootMotionTargetVelocityWorld = glm::vec3(0.0f);
	m_DebugData.rootMotionReconciledVelocityWorld = glm::vec3(0.0f);
	m_DebugData.rootMotionTargetYawRateDegreesPerSecond = 0.0f;
	m_DebugData.rootMotionReconciledYawRateDegreesPerSecond = 0.0f;
	m_DebugData.authoredRootYawDeltaDegrees = 0.0f;
	m_DebugData.appliedRootYawDeltaDegrees = 0.0f;
	m_DebugData.appliedRootMotionVelocityWorld = glm::vec3(0.0f);
	m_PrefersRootMotionThisFrame = false;
	if (!m_Settings.enabled)
		return false;

	m_DebugData.querySpeed = trajectory && trajectory->valid
		? glm::length(glm::vec2(trajectory->currentVelocityWorld.x,
			trajectory->currentVelocityWorld.z)) *
			(std::max)(m_Settings.worldToAnimationScale, kEpsilon)
		: ReadSpeedParam(parameters) * m_Settings.desiredSpeedScale;
	m_DebugData.queryDirection = ReadDirectionParam(parameters);
	const bool parameterWantsMotionMatching = ReadBoolParam(parameters, m_Settings.parameters.enabled, true);
	if (!parameterWantsMotionMatching)
	{
		m_HasLastSearchContext = false;
		m_FacingTurnRequested = false;
		m_FacingTurnDirectionSign = 0;
		m_TurnInPlaceWarping.Reset();
		return false;
	}

	if ((m_DatabaseDirty || !m_DatabaseReady) && m_Settings.autoBuild)
		BuildDatabase(clips, skeleton);
	if (!m_DatabaseReady || m_Samples.empty())
		return false;

	if (m_CurrentSample < 0 || m_CurrentSample >= static_cast<int>(m_Samples.size()))
		m_CurrentSample = 0;

	const Sample* activeSample = &m_Samples[m_CurrentSample];
	auto activeClipIt = clips.find(activeSample->clipName);
	if (activeClipIt == clips.end())
	{
		MarkDatabaseDirty();
		return false;
	}
	const std::string playbackClipName = activeSample->clipName;
	const bool playbackLoopLike = activeSample->loopLike;
	const bool playbackWasTurnLike = activeSample->turnLike;

	float wantedPlaybackRate = 1.0f;
	if (m_Settings.enableSpeedMatching)
	{
		float desiredSpeed = glm::length(glm::vec2(
			BuildDesiredVelocityRoot(parameters, m_Rig)));
		if (trajectory && trajectory->valid)
		{
			// 播放率跟随运动计划；碰撞时再按 CCT 实际消费比例回落到真实速度。
			// 直接使用上一帧实际速度会形成“动画慢 -> Root Motion 慢 -> 动画更慢”
			// 的闭环，表现为持续滑步和方向改变后的响应滞后。
			const glm::vec2 actualVelocity(
				trajectory->currentVelocityWorld.x,
				trajectory->currentVelocityWorld.z);
			const glm::vec2 plannedVelocity(
				trajectory->plannedVelocityWorld.x,
				trajectory->plannedVelocityWorld.z);
			const float consumption = glm::clamp(
				trajectory->motionConsumptionRatio, 0.0f, 1.0f);
			const glm::vec2 consumedPlan = glm::mix(
				actualVelocity, plannedVelocity, consumption);
			desiredSpeed = glm::length(consumedPlan) *
				(std::max)(m_Settings.worldToAnimationScale, kEpsilon);
		}
		if (desiredSpeed > kEpsilon && activeSample->trajectorySpeed > kEpsilon)
		{
			const float minRate = std::max(0.01f, std::min(m_Settings.minPlaybackRate, m_Settings.maxPlaybackRate));
			const float maxRate = std::max(minRate, std::max(m_Settings.minPlaybackRate, m_Settings.maxPlaybackRate));
			wantedPlaybackRate = glm::clamp(desiredSpeed / activeSample->trajectorySpeed, minRate, maxRate);
		}
	}
	const float rateAlpha = m_Settings.playbackRateSmoothing <= 0.0f
		? 1.0f
		: glm::clamp(1.0f - std::exp(-m_Settings.playbackRateSmoothing * std::max(deltaTime, 0.0f)), 0.0f, 1.0f);
	m_CurrentPlaybackRate = glm::mix(m_CurrentPlaybackRate, wantedPlaybackRate, rateAlpha);
	m_DebugData.playbackRate = m_CurrentPlaybackRate;
	const float playbackDelta = deltaTime * m_CurrentPlaybackRate;
	const float previousPlaybackTime = m_CurrentTime;
	bool loopWrapped = false;
	if (activeSample->loopLike)
	{
		m_CurrentTime = WrapClipTime(activeClipIt->second, m_CurrentTime + playbackDelta);
		loopWrapped = activeClipIt->second.duration > kEpsilon &&
		              m_CurrentTime + kEpsilon < previousPlaybackTime;
	}
	else
		m_CurrentTime = glm::clamp(m_CurrentTime + playbackDelta, 0.0f, (std::max)(0.0f, activeClipIt->second.duration));
	// Keep the interval end unwrapped for payload sampling.  Pose time is
	// wrapped, but Root Motion/events need the monotonic time to integrate the
	// authored loop seam in the forward direction.
	const float outgoingPlaybackTime = activeSample->loopLike
		? previousPlaybackTime + playbackDelta : m_CurrentTime;
	bool switchedThisFrame = false;
	const float outgoingLeftContact = m_LeftFootPlantWeight;
	const float outgoingRightContact = m_RightFootPlantWeight;
	// Keep the logical current sample synchronized with playback.  Holding the
	// sample index at the original transition frame makes continuation, contact
	// phase and current-cost comparisons stale after the first frame.
	if (const auto sampleIt = m_ClipSampleIndices.find(activeSample->clipName);
	    sampleIt != m_ClipSampleIndices.end() && !sampleIt->second.empty())
	{
		const std::vector<int>& clipSamples = sampleIt->second;
		const float samplePosition = (std::max)(0.0f, m_CurrentTime * m_Settings.sampleRate);
		const size_t lower = (std::min)(
			clipSamples.size() - 1,
			static_cast<size_t>(std::floor(samplePosition)));
		size_t upper = lower + 1;
		if (upper >= clipSamples.size())
			upper = activeSample->loopLike ? 0 : lower;
		const float phaseAlpha = upper == lower ? 0.0f : samplePosition - std::floor(samplePosition);
		const size_t nearest = phaseAlpha < 0.5f ? lower : upper;
		m_CurrentSample = sampleIt->second[nearest];
		activeSample = &m_Samples[m_CurrentSample];
	}
	float targetLeftContact = 0.0f;
	float targetRightContact = 0.0f;
	SampleContactWeights(m_CurrentSample, m_CurrentTime, targetLeftContact, targetRightContact);
	if (loopWrapped)
		BeginContactTransition(outgoingLeftContact, outgoingRightContact, targetLeftContact, targetRightContact);
	else
		AdvanceContactWeights(deltaTime, targetLeftContact, targetRightContact);
	const float trajectoryHorizon = (std::max)(m_Settings.schema.futureTimes[0], kEpsilon);
	const glm::vec3 sampledTrajectoryVelocity(
		activeSample->rawFeature[0] / trajectoryHorizon,
		activeSample->rawFeature[1] / trajectoryHorizon,
		0.0f);
	const float trajectoryAlpha = 1.0f - std::exp(
		-(std::max)(m_Settings.trajectoryResponsiveness, 0.0f) * (std::max)(deltaTime, 0.0f));
	if (trajectory && trajectory->valid)
	{
		m_CurrentTrajectoryVelocityRoot = Vans::WorldToAnimationPlanar(
			trajectory->currentVelocityWorld, trajectory->currentFacingYaw) *
			(std::max)(m_Settings.worldToAnimationScale, kEpsilon);
	}
	else
		m_CurrentTrajectoryVelocityRoot = glm::mix(
			m_CurrentTrajectoryVelocityRoot, sampledTrajectoryVelocity, trajectoryAlpha);
	std::vector<VansBoneTransform> currentLocal;
	SamplePose(activeClipIt->second, m_CurrentTime, skeleton, currentLocal);
	if (loopWrapped)
	{
		// Crossing an authored loop seam is still continuous playback, not an MM
		// switch.  Preserve the outgoing pose and velocity while the first frames
		// of the new cycle settle, which hides small non-seamless authoring errors.
		std::vector<VansBoneTransform> seamFuture;
		const float velocityDt = 1.0f / (std::max)(m_Settings.sampleRate, 1.0f);
		SamplePose(activeClipIt->second,
		           ResolveClipTime(activeClipIt->second, m_CurrentTime + velocityDt, true),
		           skeleton,
		           seamFuture);
		BeginInertialTransition(currentLocal, seamFuture, velocityDt);
	}
	const float transitionCompletionWindow =
		2.0f / (std::max)(1.0f, m_Settings.sampleRate);
	const bool activeTransitionComplete =
		!activeSample->loopLike &&
		m_CurrentTime >= (std::max)(
			0.0f, activeClipIt->second.duration - transitionCompletionWindow);
	const bool activeFacingTurnInProgress =
		activeSample->turnLike && !activeTransitionComplete;
	const bool activePivotInProgress =
		activeSample->pivotLike && !activeTransitionComplete;

	const std::vector<VansBoneTransform>& queryLocal =
		(m_LastOutputLocalPose.size() == skeleton.bones.size()) ? m_LastOutputLocalPose : currentLocal;
	std::vector<glm::mat4> currentModel;
	if (!BuildModelSpacePose(queryLocal, skeleton, currentModel))
		return false;
	if (!m_PreviousQueryModelPose.empty() && deltaTime > kEpsilon &&
	    m_PreviousQueryModelPose.size() == currentModel.size())
	{
		const glm::mat4 rootModel = currentModel[m_Rig.root];
		const glm::vec3 rawLeftFootVelocity = TransformVectorToRootSpace(rootModel,
			(ExtractTranslation(currentModel[m_Rig.leftFoot]) - ExtractTranslation(m_PreviousQueryModelPose[m_Rig.leftFoot])) / deltaTime);
		const glm::vec3 rawRightFootVelocity = TransformVectorToRootSpace(rootModel,
			(ExtractTranslation(currentModel[m_Rig.rightFoot]) - ExtractTranslation(m_PreviousQueryModelPose[m_Rig.rightFoot])) / deltaTime);
		const glm::vec3 rawPelvisVelocity = TransformVectorToRootSpace(rootModel,
			(ExtractTranslation(currentModel[m_Rig.pelvis]) - ExtractTranslation(m_PreviousQueryModelPose[m_Rig.pelvis])) / deltaTime);
		const float alpha = 1.0f - std::exp(-deltaTime / 0.10f);
		if (m_HasQueryVelocity)
		{
			m_CurrentLeftFootVelocity = glm::mix(m_CurrentLeftFootVelocity, rawLeftFootVelocity, alpha);
			m_CurrentRightFootVelocity = glm::mix(m_CurrentRightFootVelocity, rawRightFootVelocity, alpha);
			m_CurrentPelvisVelocity = glm::mix(m_CurrentPelvisVelocity, rawPelvisVelocity, alpha);
		}
		else
		{
			m_CurrentLeftFootVelocity = rawLeftFootVelocity;
			m_CurrentRightFootVelocity = rawRightFootVelocity;
			m_CurrentPelvisVelocity = rawPelvisVelocity;
			m_HasQueryVelocity = true;
		}
	}
	m_PreviousQueryModelPose = currentModel;

	FeatureVector query = BuildQueryFeature(
		parameters, queryLocal, skeleton, m_Rig, trajectory);
	m_QueryIntentSpeed01 = ReadSpeedParam(parameters);
	m_QueryIntentDirection = ReadDirectionParam(parameters);
	m_QueryDesiredVelocityRoot = BuildDesiredVelocityRoot(parameters, m_Rig);
	if (trajectory && trajectory->valid)
	{
		const glm::vec3 desiredLocalVelocity = Vans::WorldToLocomotionLocalPlanar(
			trajectory->desiredVelocityWorld, trajectory->currentFacingYaw);
		m_QueryDesiredVelocityRoot = Vans::EngineLocalToAnimationPlanar(desiredLocalVelocity) *
			(std::max)(m_Settings.worldToAnimationScale, kEpsilon);
		const float desiredAnimationSpeed = glm::length(glm::vec2(
			m_QueryDesiredVelocityRoot.x, m_QueryDesiredVelocityRoot.y));
		m_QueryIntentSpeed01 = glm::clamp(desiredAnimationSpeed /
			(std::max)(m_Settings.desiredSpeedScale, kEpsilon), 0.0f, 1.0f);
		// 方向语义来自玩家在移动参考系中的输入，而不是已经被相机旋转后的
		// 世界速度。持续按 W 转动相机应改变未来世界轨迹，但仍属于 Forward
		// 数据库方向；否则每个相机采样都会触发一次方向桶切换。
		if (glm::length(trajectory->moveInputLocal) > kEpsilon)
			m_QueryIntentDirection = std::atan2(
				trajectory->moveInputLocal.x, trajectory->moveInputLocal.y);
	}
	const float speed01 = m_QueryIntentSpeed01;
	const float direction = m_QueryIntentDirection;
	const int moveState = ReadMoveStateParam(parameters);
	const bool isCrouching = ReadCrouchingParam(parameters);
	const bool isAirborne = trajectory && trajectory->valid && trajectory->hasGrounding
		? !trajectory->grounded
		: ReadAirborneParam(parameters);
	const bool isMoving = speed01 >= m_Settings.states.idleSpeedThreshold;
	m_RequestedMoveState = ResolveDesiredMoveState(parameters);
	m_EffectiveMoveState = ResolveDirectionalFallbackMoveState(m_RequestedMoveState);
	m_DirectionalStateFallback = m_EffectiveMoveState != m_RequestedMoveState;
	const int desiredMoveState = m_EffectiveMoveState;
	m_PivotDatabaseAvailable = HasPivotDatabaseForState(desiredMoveState);
	m_UrgentDirectionChange = false;
	// Pivot 来自预测轨迹的速度过零点，而不是单帧输入边沿。相机连续转动会
	// 改变未来轨迹，但只有真实换向需要 Pivot；同时请求可在片段中途退出，
	// 避免 3~6 秒的 Pivot 素材变成互斥状态锁。
	if (m_PivotDatabaseAvailable && trajectory && trajectory->valid &&
	    trajectory->hasDirectionChange && !isAirborne && isMoving)
	{
		const float actualSpeed = glm::length(glm::vec2(
			trajectory->currentVelocityWorld.x, trajectory->currentVelocityWorld.z));
		const float enterAngle = glm::clamp(m_Settings.pivotEnterAngleDegrees, 0.0f, 180.0f);
		const float exitAngle = glm::clamp(m_Settings.pivotExitAngleDegrees, 0.0f, enterAngle);
		const bool predictedPivotIsRelevant =
			trajectory->hasPredictedPivot &&
			trajectory->predictedPivotTime <=
				(std::max)(0.0f, m_Settings.pivotPredictionLeadTime);
		if (!m_PivotRequested)
			m_PivotRequested = actualSpeed >= m_Settings.pivotMinSpeed &&
				predictedPivotIsRelevant &&
				trajectory->directionChangeDegrees >= enterAngle;
		const bool pivotMinimumPlaybackSatisfied =
			!activeSample->pivotLike ||
			m_CurrentTime >= (std::max)(0.0f, m_Settings.pivotMinimumPlaybackTime);
		if (m_PivotRequested && pivotMinimumPlaybackSatisfied &&
			(actualSpeed < m_Settings.pivotMinSpeed ||
			 !predictedPivotIsRelevant ||
			 trajectory->directionChangeDegrees <= exitAngle))
			m_PivotRequested = false;
		m_UrgentDirectionChange = m_PivotRequested &&
			trajectory->predictedPivotTime <=
				(std::max)(0.0f, m_Settings.pivotUrgentPredictionTime) &&
			trajectory->directionChangeDegrees >=
				m_Settings.urgentDirectionChangeDegrees;
	}
	else if (!activeSample->pivotLike ||
		m_CurrentTime >= (std::max)(0.0f, m_Settings.pivotMinimumPlaybackTime))
	{
		m_PivotRequested = false;
	}
	m_QueryFacingDeltaDegrees = 0.0f;
	if (trajectory && trajectory->valid && trajectory->hasFacing && !isAirborne)
	{
		m_QueryFacingDeltaDegrees = std::remainder(
			trajectory->desiredFacingYaw - trajectory->currentFacingYaw, 360.0f);
		const float enterThreshold = (std::max)(
			0.0f, m_Settings.facingTurnEnterThresholdDegrees);
		const float exitThreshold = glm::clamp(
			m_Settings.facingTurnExitThresholdDegrees, 0.0f, enterThreshold);
		const float exitYawRate = (std::max)(
			0.0f, m_Settings.facingTurnExitYawRateDegreesPerSecond);
		const float absoluteFacingError = std::abs(m_QueryFacingDeltaDegrees);
		const float farFutureError = std::remainder(
			trajectory->future.back().facingYaw - trajectory->currentFacingYaw, 360.0f);
		// Moving turns use angular-velocity look-ahead. Turn-in-place selects its arc
		// from the instantaneous error, but may finish an already playing one-shot
		// while the camera continues in the same direction. The completed clip still
		// exits through a loop; angular velocity never authorizes a time teleport.
		const bool useMovingFacingPolicy = isMoving;
		const bool cameraFacingStillMoving =
			std::abs(trajectory->desiredFacingYawRate) > exitYawRate;
		const int cameraFacingDirectionSign = trajectory->desiredFacingYawRate >= 0.0f ? 1 : -1;
		const bool cameraContinuesActiveIdleTurn =
			!useMovingFacingPolicy &&
			activeFacingTurnInProgress &&
			cameraFacingStillMoving &&
			activeSample->turnDirectionSign == cameraFacingDirectionSign;
		// 移动中由未来轨迹搜索负责选择步态，再由 Root Motion Steering 连续
		// 修正剩余朝向误差。离散 Turn 只用于停步状态，否则镜头每次采样都会
		// 使 Turn one-shot 与 Move loop 互相争抢。
		const bool shouldEnterFacingTurn =
			!useMovingFacingPolicy && absoluteFacingError >= enterThreshold;
		if (useMovingFacingPolicy)
			m_FacingTurnRequested = false;

		if (!m_FacingTurnRequested)
			m_FacingTurnRequested = shouldEnterFacingTurn;
		else if (useMovingFacingPolicy &&
			absoluteFacingError <= exitThreshold && !cameraFacingStillMoving)
			m_FacingTurnRequested = false;
		else if (!useMovingFacingPolicy && activeFacingTurnInProgress &&
			absoluteFacingError <= exitThreshold && !cameraContinuesActiveIdleTurn)
			m_FacingTurnRequested = false;
		else if (!useMovingFacingPolicy && !activeFacingTurnInProgress &&
			absoluteFacingError < enterThreshold)
			m_FacingTurnRequested = false;

		if (m_FacingTurnRequested)
		{
			float directionSignal = useMovingFacingPolicy
				? farFutureError : m_QueryFacingDeltaDegrees;
			// At the +/-180 degree wrap boundary the shortest signed error changes
			// sign even though the camera is still rotating continuously. Prefer the
			// measured view yaw rate there so left/right Turn clips do not ping-pong.
			if (!useMovingFacingPolicy && absoluteFacingError >= 170.0f &&
				cameraFacingStillMoving)
			{
				directionSignal = trajectory->desiredFacingYawRate;
			}
			if (std::abs(directionSignal) <= exitThreshold && cameraFacingStillMoving)
				directionSignal = trajectory->desiredFacingYawRate;
			if (std::abs(directionSignal) <= kEpsilon)
				directionSignal = m_QueryFacingDeltaDegrees;
			int directionSign = directionSignal >= 0.0f ? 1 : -1;
			const bool keepActiveTurnSelection =
				activeFacingTurnInProgress &&
				(activeSample->turnDirectionSign == directionSign ||
				 absoluteFacingError < enterThreshold);
			if (keepActiveTurnSelection)
				directionSign = activeSample->turnDirectionSign;
			m_FacingTurnDirectionSign = directionSign;
		}
	}
	else
		m_FacingTurnRequested = false;
	// 大角度速度换向优先保证行进方向；相机朝向仍保留在轨迹中，待 Pivot/换向
	// 稳定后继续由 Facing Turn 匹配，避免 Turn 数据库排除所有目标方向循环动作。
	if (m_UrgentDirectionChange)
		m_FacingTurnRequested = false;
	if (!m_FacingTurnRequested)
	{
		m_FacingTurnDirectionSign = 0;
	}
	constexpr float kPi = 3.14159265358979323846f;
	constexpr float kTwoPi = kPi * 2.0f;
	float wrappedDirection = std::fmod(direction, kTwoPi);
	if (wrappedDirection < 0.0f)
		wrappedDirection += kTwoPi;
	const int directionBucket = static_cast<int>((wrappedDirection + kPi * 0.125f) / (kPi * 0.25f)) & 7;
	const bool directionChanged =
		m_HasLastSearchContext &&
		m_LastDirectionBucket != directionBucket;
	const bool locomotionDirectionContextChanged =
		directionChanged && !m_FacingTurnRequested;
	const bool facingTurnContextChanged =
		!m_HasLastSearchContext ||
		m_LastFacingTurnRequested != m_FacingTurnRequested ||
		(m_FacingTurnRequested &&
		 m_LastFacingTurnDirectionSign != m_FacingTurnDirectionSign);
	const bool pivotContextChanged =
		!m_HasLastSearchContext || m_LastPivotRequested != m_PivotRequested;
	const bool searchContextChanged =
		!m_HasLastSearchContext ||
		m_LastMoveState != moveState ||
		locomotionDirectionContextChanged ||
		pivotContextChanged ||
		facingTurnContextChanged ||
		m_LastCrouching != isCrouching ||
		m_LastAirborne != isAirborne ||
		m_LastMoving != isMoving;
	if (searchContextChanged)
		m_TimeSinceSearch = (std::max)(m_TimeSinceSearch, m_Settings.searchThrottle);
	m_HasLastSearchContext = true;
	m_LastMoveState = moveState;
	m_LastDirectionBucket = directionBucket;
	m_LastCrouching = isCrouching;
	m_LastAirborne = isAirborne;
	m_LastMoving = isMoving;
	m_LastPivotRequested = m_PivotRequested;
	m_LastFacingTurnRequested = m_FacingTurnRequested;
	m_LastFacingTurnDirectionSign = m_FacingTurnDirectionSign;
	const bool continueCompletedFacingTurn =
		activeTransitionComplete && activeSample->turnLike && m_FacingTurnRequested;
	// Air clips are a single authored jump/fall/land chain.  Their completed
	// sample must remain in the Air domain until the airborne parameter changes;
	// otherwise the generic transition-exit rule can briefly expose a grounded
	// database between JumpStart/Fall/Land and create a visible hitch.
	const bool keepCompletedAirSample =
		activeSample && activeSample->airLike &&
		(isAirborne || !activeSample->airLandLike);
	const bool forceFinishedTransitionExit =
		activeTransitionComplete && !continueCompletedFacingTurn &&
		!keepCompletedAirSample;
	ResolveActiveDatabases(parameters, forceFinishedTransitionExit);
	// Selector rows define where a *new* sample may be selected. They do not
	// invalidate an authored transition that is already playing. UE keeps the
	// continuing pose separate from the candidate databases for exactly this
	// reason: Start/Stop/Pace/Pivot may finish even after the selector moves to
	// the target locomotion domain.
	const bool activeAuthoredTransitionInProgress =
		activeSample && activeSample->transitionLike && !activeTransitionComplete;
	const bool activeSampleOutsideSearchDomain =
		activeSample && !m_ActiveDatabaseIndices.empty() &&
		std::find(m_ActiveDatabaseIndices.begin(), m_ActiveDatabaseIndices.end(),
			activeSample->databaseIndex) == m_ActiveDatabaseIndices.end() &&
		!activeAuthoredTransitionInProgress;
	m_DebugData.activeDatabases.clear();
	for (const int databaseIndex : m_ActiveDatabaseIndices)
	{
		if (databaseIndex >= 0 && databaseIndex < static_cast<int>(m_Settings.databases.size()))
			m_DebugData.activeDatabases.push_back(m_Settings.databases[databaseIndex].name);
	}
	m_DebugData.querySpeed = speed01 * m_Settings.desiredSpeedScale;
	m_DebugData.queryDirection = direction;
	m_DebugData.queryFacingDeltaDegrees = m_QueryFacingDeltaDegrees;
	if (trajectory && trajectory->valid)
	{
		m_DebugData.currentFacingYawDegrees = trajectory->currentFacingYaw;
		m_DebugData.desiredFacingYawDegrees = trajectory->desiredFacingYaw;
		m_DebugData.desiredFacingYawRateDegreesPerSecond = trajectory->desiredFacingYawRate;
		if (!trajectory->hasFacing)
		{
			m_DebugData.facingTurnState = "Unavailable";
			m_DebugData.facingTurnGateReason = "MissingFacingIntent";
		}
		else if (isAirborne)
		{
			m_DebugData.facingTurnState = "Unavailable";
			m_DebugData.facingTurnGateReason = "Airborne";
		}
		else if (isMoving)
		{
			m_DebugData.facingTurnState = "MovingSteering";
			m_DebugData.facingTurnGateReason = "Moving";
		}
		else if (m_FacingTurnRequested)
		{
			m_DebugData.facingTurnState = continueCompletedFacingTurn ? "Replanning" : "Turning";
			m_DebugData.facingTurnGateReason = "None";
		}
		else
		{
			m_DebugData.facingTurnState = "Aligned";
			m_DebugData.facingTurnGateReason = "BelowThreshold";
		}
	}
	m_DebugData.pivotRequested = m_PivotRequested;
	m_DebugData.pivotDatabaseAvailable = m_PivotDatabaseAvailable;
	m_DebugData.urgentDirectionChange = m_UrgentDirectionChange;
	m_DebugData.requestedMoveState = m_RequestedMoveState;
	m_DebugData.effectiveMoveState = m_EffectiveMoveState;
	m_DebugData.directionalStateFallback = m_DirectionalStateFallback;
	if (trajectory && trajectory->valid)
	{
		m_DebugData.trajectoryOriginWorld = trajectory->originWorld;
		m_DebugData.actualVelocityWorld = trajectory->currentVelocityWorld;
		m_DebugData.plannedVelocityWorld = trajectory->plannedVelocityWorld;
		m_DebugData.desiredVelocityWorld = trajectory->desiredVelocityWorld;
		m_DebugData.moveInputLocal = trajectory->moveInputLocal;
		m_DebugData.movementReferenceYaw = trajectory->movementReferenceYaw;
		m_DebugData.movementReferenceYawRate = trajectory->movementReferenceYawRate;
		m_DebugData.plannedFacingYaw = trajectory->plannedFacingYaw;
		m_DebugData.trajectoryHistory = trajectory->history;
		m_DebugData.trajectoryFuture = trajectory->future;
		m_DebugData.directionChangeDegrees = trajectory->directionChangeDegrees;
		m_DebugData.inputDirectionChangeDegrees = trajectory->inputDirectionChangeDegrees;
		m_DebugData.predictedPivotPositionWorld = trajectory->predictedPivotPositionWorld;
		m_DebugData.predictedPivotTime = trajectory->predictedPivotTime;
		m_DebugData.hasPredictedPivot = trajectory->hasPredictedPivot;
		m_DebugData.motionConsumptionRatio = trajectory->motionConsumptionRatio;
		m_DebugData.movementBlocked = trajectory->movementBlocked;
	}
	else
	{
		m_DebugData.trajectoryOriginWorld = glm::vec3(0.0f);
		m_DebugData.actualVelocityWorld = glm::vec3(0.0f);
		m_DebugData.plannedVelocityWorld = glm::vec3(0.0f);
		m_DebugData.desiredVelocityWorld = glm::vec3(0.0f);
		m_DebugData.moveInputLocal = glm::vec2(0.0f);
		m_DebugData.movementReferenceYaw = 0.0f;
		m_DebugData.movementReferenceYawRate = 0.0f;
		m_DebugData.plannedFacingYaw = 0.0f;
		m_DebugData.directionChangeDegrees = 0.0f;
		m_DebugData.inputDirectionChangeDegrees = 0.0f;
		m_DebugData.predictedPivotTime = 0.0f;
		m_DebugData.hasPredictedPivot = false;
		m_DebugData.motionConsumptionRatio = 1.0f;
		m_DebugData.movementBlocked = false;
	}
	m_DebugData.facingTurnRequested = m_FacingTurnRequested;
	m_DebugData.facingTurnDirectionSign = m_FacingTurnDirectionSign;
	m_DebugData.facingTurnBucketDelta = activeSample->turnLike
		? activeSample->turnBucketDelta : 0;
	NormalizeFeature(query);

	m_TimeSinceSearch += deltaTime;
	m_TimeSinceSwitch += deltaTime;
	if (m_TimeSinceSearch >= m_Settings.searchThrottle)
	{
		m_TimeSinceSearch = 0.0f;

		FeatureVector currentFeature = ExtractDatabaseFeature(activeClipIt->second, m_CurrentTime, activeSample->loopLike, skeleton, m_Rig);
		// Runtime phase is interpolated from the database contact curves.  Keep
		// current-cost comparison in the same feature domain as the candidates.
		currentFeature[kContactBegin] = m_LeftFootPlantWeight;
		currentFeature[kContactBegin + 1] = m_RightFootPlantWeight;
		NormalizeFeature(currentFeature);
		float currentTrajectory = 0.0f;
		float currentPose = 0.0f;
		float currentContact = 0.0f;
		const float currentCost = ComputeCost(query, currentFeature, currentTrajectory, currentPose, currentContact);
		MatchResult best = FindBestMatch(
			query, parameters, trajectory,
			forceFinishedTransitionExit, continueCompletedFacingTurn);
		const bool bestIsTargetLoop =
			best.sampleIndex >= 0 &&
			m_Samples[best.sampleIndex].loopLike;
		const bool shouldExitFinishedTransition = activeTransitionComplete && bestIsTargetLoop;
		const bool activeMovingSample = activeSample && IsMovingPlaybackSample(*activeSample);
		const bool shouldEnterStartTransition =
			searchContextChanged &&
			best.sampleIndex >= 0 &&
			m_Samples[best.sampleIndex].startLike &&
			isMoving &&
			!activeMovingSample;
		const bool bestIsFacingTurn =
			best.sampleIndex >= 0 &&
			m_Samples[best.sampleIndex].turnLike &&
			m_FacingTurnRequested;
		const bool activeMatchesFacingTurn =
			activeSample->turnLike && !activeTransitionComplete &&
			(activeSample->turnDirectionSign == 0 ||
			 activeSample->turnDirectionSign == m_FacingTurnDirectionSign);
		const bool shouldEnterFacingTurn =
			bestIsFacingTurn &&
			!activeMatchesFacingTurn &&
			(facingTurnContextChanged || activeSample->loopLike || activeTransitionComplete);
		const bool shouldEnterPivot =
			best.sampleIndex >= 0 &&
			m_Samples[best.sampleIndex].pivotLike &&
			m_PivotRequested &&
			!activePivotInProgress;
		const bool bestIsContextTransition =
			best.sampleIndex >= 0 &&
			m_Samples[best.sampleIndex].transitionLike &&
			(m_Samples[best.sampleIndex].startLike ||
			 m_Samples[best.sampleIndex].stopLike ||
			 m_Samples[best.sampleIndex].pivotLike ||
			 m_Samples[best.sampleIndex].paceTransitionLike);
		const bool contextTransitionHasValidSource =
			bestIsContextTransition &&
			m_CurrentSample >= 0 &&
			m_CurrentSample < static_cast<int>(m_Samples.size()) &&
			(m_Samples[best.sampleIndex].sourceMoveState == m_Samples[m_CurrentSample].targetMoveState ||
			 m_Samples[m_CurrentSample].idleLike);
		const bool contextTransitionChangesRole =
			bestIsContextTransition &&
			m_CurrentSample >= 0 &&
			m_CurrentSample < static_cast<int>(m_Samples.size()) &&
			(m_Samples[best.sampleIndex].startLike != m_Samples[m_CurrentSample].startLike ||
			 m_Samples[best.sampleIndex].stopLike != m_Samples[m_CurrentSample].stopLike ||
			 m_Samples[best.sampleIndex].pivotLike != m_Samples[m_CurrentSample].pivotLike ||
			 m_Samples[best.sampleIndex].idleLike != m_Samples[m_CurrentSample].idleLike ||
			 m_Samples[best.sampleIndex].loopLike != m_Samples[m_CurrentSample].loopLike);
		const bool shouldEnterSelectedContextTransition =
			shouldEnterStartTransition ||
			(searchContextChanged &&
			 contextTransitionHasValidSource &&
			 (m_Samples[best.sampleIndex].targetMoveState != m_Samples[m_CurrentSample].targetMoveState ||
			  contextTransitionChangesRole));
		const bool shouldEnterContextTransition =
			shouldEnterSelectedContextTransition ||
			shouldEnterPivot ||
			shouldEnterFacingTurn;
		// Search context changes may request a new search immediately, but they do
		// not all authorize an immediate clip switch. Only true state transitions
		// and the first entry into a facing turn can bypass the dwell interval.
		const bool shouldBypassSwitchInterval =
			shouldExitFinishedTransition ||
			shouldEnterStartTransition ||
			shouldEnterPivot ||
			activeSampleOutsideSearchDomain ||
			(shouldEnterFacingTurn && (!activeSample->turnLike || activeTransitionComplete)) ||
			m_CurrentSample < 0;
		float requiredImprovement = searchContextChanged
			? m_Settings.minSwitchCostImprovement * 0.5f
			: m_Settings.minSwitchCostImprovement;
		const float continuationCost = (std::max)(
			0.0f, currentCost - (std::max)(0.0f, m_Settings.continuationBias));
		if (!searchContextChanged)
		{
			const float relativeImprovement = continuationCost *
				glm::clamp(m_Settings.minSwitchCostRatio, 0.0f, 0.95f);
			requiredImprovement = (std::max)(requiredImprovement, relativeImprovement);
		}
		const bool improvesEnough =
			best.sampleIndex >= 0 &&
			(best.totalCost + requiredImprovement < continuationCost ||
			 activeSampleOutsideSearchDomain ||
			 (m_UrgentDirectionChange && !activePivotInProgress) ||
			 shouldEnterContextTransition ||
			 shouldExitFinishedTransition ||
			 m_CurrentSample < 0);
		const bool canInterruptBlend =
			!m_Blending ||
			activeSampleOutsideSearchDomain ||
			(m_UrgentDirectionChange && !activePivotInProgress) ||
			shouldEnterContextTransition ||
			shouldExitFinishedTransition ||
			m_BlendElapsed >= m_Settings.inertializationMaxDuration *
				glm::clamp(m_Settings.blendInterruptFraction, 0.0f, 1.0f);
		const bool switchIntervalReady =
			shouldBypassSwitchInterval ||
			m_TimeSinceSwitch >= m_Settings.minSwitchInterval;
		const bool canSwitchNow =
			best.sampleIndex >= 0 &&
			improvesEnough &&
			canInterruptBlend &&
			switchIntervalReady;
		if (best.sampleIndex >= 0 &&
		    canSwitchNow)
		{
			switchedThisFrame = true;
			const float sourceLeftContact = m_LeftFootPlantWeight;
			const float sourceRightContact = m_RightFootPlantWeight;
			m_CurrentSample = best.sampleIndex;
			m_CurrentTime = m_Samples[m_CurrentSample].time;
			m_CurrentCost = best.totalCost;
			m_TimeSinceSwitch = 0.0f;
			if (shouldExitFinishedTransition && m_FacingTurnRequested)
				m_TimeSinceSearch = m_Settings.searchThrottle;
			m_PreviousQueryModelPose.clear();
			m_CurrentLeftFootVelocity = glm::vec3(0.0f);
			m_CurrentRightFootVelocity = glm::vec3(0.0f);
			m_CurrentPelvisVelocity = glm::vec3(0.0f);
			m_HasQueryVelocity = false;
			++m_SwitchCount;

			activeSample = &m_Samples[m_CurrentSample];
			activeClipIt = clips.find(activeSample->clipName);
			if (activeClipIt == clips.end())
			{
				MarkDatabaseDirty();
				return false;
			}
			SamplePose(activeClipIt->second, m_CurrentTime, skeleton, currentLocal);
			std::vector<VansBoneTransform> targetFuture;
			const float velocityDt = 1.0f / (std::max)(m_Settings.sampleRate, 1.0f);
			SamplePose(activeClipIt->second,
			           ResolveClipTime(activeClipIt->second, m_CurrentTime + velocityDt, activeSample->loopLike),
			           skeleton,
			           targetFuture);
			BeginInertialTransition(currentLocal, targetFuture, velocityDt);
			float switchedLeftContact = 0.0f;
			float switchedRightContact = 0.0f;
			SampleContactWeights(m_CurrentSample, m_CurrentTime, switchedLeftContact, switchedRightContact);
			BeginContactTransition(sourceLeftContact, sourceRightContact,
			                       switchedLeftContact, switchedRightContact);
		}
		else
		{
			m_CurrentCost = currentCost;
		}

		m_DebugData.currentCost = currentCost;
		m_DebugData.trajectoryCost = currentTrajectory;
		m_DebugData.poseCost = currentPose;
		m_DebugData.contactCost = currentContact;
		m_DebugData.biasCost = 0.0f;
		m_DebugData.turnWarpEndpointCost = best.sampleIndex >= 0
			? best.turnEndpointCost : 0.0f;
		if (best.sampleIndex >= 0)
		{
			const Sample& selectedSample = m_Samples[best.sampleIndex];
			m_DebugData.selectedClip = selectedSample.clipName;
			m_DebugData.selectedTime = selectedSample.time;
			const glm::vec3 selectedCandidateVelocityAnimation(
				selectedSample.rawFeature[kTrajectoryVelocityBegin],
				selectedSample.rawFeature[kTrajectoryVelocityBegin + 1],
				0.0f);
			m_DebugData.selectedCandidateVelocityWorld = Vans::AnimationToWorldPlanar(
				selectedCandidateVelocityAnimation /
					(std::max)(m_Settings.worldToAnimationScale, kEpsilon),
				trajectory && trajectory->valid ? trajectory->currentFacingYaw : 0.0f);
		}
		else
		{
			m_DebugData.selectedClip = activeSample->clipName;
			m_DebugData.selectedTime = m_CurrentTime;
			m_DebugData.selectedCandidateVelocityWorld = glm::vec3(0.0f);
		}
	}

	activeSample = &m_Samples[m_CurrentSample];
	activeClipIt = clips.find(activeSample->clipName);
	if (activeClipIt == clips.end())
	{
		MarkDatabaseDirty();
		return false;
	}

	std::vector<VansBoneTransform> target;
	SamplePose(activeClipIt->second, m_CurrentTime, skeleton, target);
	std::vector<VansBoneTransform> outputLocalPose;
	ApplyInertialization(deltaTime, target, outputLocalPose);

	VansAnimationSampleRequest request;
	// The pose switch happens after this frame's source clip was advanced.  A
	// destination interval would either be zero or run backwards when matching
	// an earlier point in the same clip, so movement for the switch frame must
	// come from the outgoing playback interval.
	request.previousTime = switchedThisFrame ? m_CurrentTime : previousPlaybackTime;
	request.currentTime = switchedThisFrame ? m_CurrentTime : outgoingPlaybackTime;
	request.startTime = 0.0f;
	request.endTime = activeClipIt->second.duration;
	request.loop = activeSample->loopLike;
	request.rootMotionBoneIndex = m_Rig.trajectoryRoot;
	request.sourceNodeId = VansAnimationStableId("MotionMatching");
	if (!VansAnimationSampler::Sample(activeClipIt->second, skeleton, request, outPayload))
		return false;
	outPayload.localPose.assign(outputLocalPose.begin(), outputLocalPose.end());
	if (switchedThisFrame)
	{
		const auto outgoingClipIt = clips.find(playbackClipName);
		if (outgoingClipIt != clips.end())
		{
			VansAnimationSampleRequest outgoingRequest;
			outgoingRequest.previousTime = previousPlaybackTime;
			outgoingRequest.currentTime = outgoingPlaybackTime;
			if (playbackWasTurnLike)
			{
				const auto profileIndexIt =
					m_ClipTurnYawProfileIndices.find(playbackClipName);
				if (profileIndexIt != m_ClipTurnYawProfileIndices.end() &&
					profileIndexIt->second >= 0 &&
					profileIndexIt->second < static_cast<int>(m_TurnYawProfiles.size()))
				{
					const TurnYawProfile& profile =
						m_TurnYawProfiles[profileIndexIt->second];
					// Turn 的完成判断与 Yaw Profile 共用同一个逻辑端点。
					// 切换帧可能跨过该端点，Root Motion 必须裁到端点，不能把
					// 已从可达性积分中排除的尾部 Yaw 再提交给 CCT。
					outgoingRequest.currentTime = (std::max)(
						outgoingRequest.previousTime,
						(std::min)(outgoingRequest.currentTime,
							profile.durationSeconds));
				}
			}
			outgoingRequest.startTime = 0.0f;
			outgoingRequest.endTime = outgoingClipIt->second.duration;
			outgoingRequest.loop = playbackLoopLike;
			outgoingRequest.rootMotionBoneIndex = m_Rig.trajectoryRoot;
			outgoingRequest.sourceNodeId = request.sourceNodeId;
			VansPosePayload outgoingPayload;
			if (VansAnimationSampler::Sample(
				outgoingClipIt->second, skeleton, outgoingRequest, outgoingPayload) &&
			    outgoingPayload.rootMotion.valid)
			{
				outPayload.rootMotion = outgoingPayload.rootMotion;
			}
		}
	}
	if (outPayload.rootMotion.valid && deltaTime > kEpsilon)
	{
		const float outgoingYawRate =
			ExtractRootMotionYawDegrees(outPayload.rootMotion.rotation) / deltaTime;
		m_DebugData.authoredRootYawDeltaDegrees = outgoingYawRate * deltaTime;
		if (switchedThisFrame)
		{
			// 切换帧仍消费源片段的完整 Root Motion 区间；从下一帧开始把
			// 该线/角速度连续地收敛到目标片段，而不是修改 CCT Transform。
			// Turn-in-place Root Rotation is the authoritative CCT rotation. Angular
			// velocity reconciliation changes its integral and leaves a residual
			// facing error, so turn boundaries rely on pose inertialization instead.
			if (playbackWasTurnLike || activeSample->turnLike)
				m_RootMotionReconciler.Reset();
			else
				m_RootMotionReconciler.RequestTransition(
					outPayload.rootMotion.translation / deltaTime,
					outgoingYawRate);
		}
		else
		{
			const RootMotionReconciliationResult reconciliation =
				m_RootMotionReconciler.Apply(
					deltaTime,
					outPayload.rootMotion.translation,
					outPayload.rootMotion.rotation);
			m_DebugData.rootMotionReconciliationActive = reconciliation.active;
			m_DebugData.rootMotionTargetYawRateDegreesPerSecond =
				reconciliation.targetYawRateDegreesPerSecond;
			m_DebugData.rootMotionReconciledYawRateDegreesPerSecond =
				reconciliation.appliedYawRateDegreesPerSecond;
			const float rootVelocityToWorld =
				m_Settings.motionModel.rootMotionToWorldScale;
			const float facingYaw = trajectory && trajectory->valid
				? trajectory->currentFacingYaw : 0.0f;
			m_DebugData.rootMotionTargetVelocityWorld = Vans::AnimationToWorldPlanar(
				reconciliation.targetVelocityAnimation * rootVelocityToWorld,
				facingYaw);
			m_DebugData.rootMotionReconciledVelocityWorld = Vans::AnimationToWorldPlanar(
				reconciliation.appliedVelocityAnimation * rootVelocityToWorld,
				facingYaw);
		}
	}
	const TurnYawProfile* turnWarpProfile = nullptr;
	int turnWarpProfileIndex = -1;
	float turnWarpPreviousTime = previousPlaybackTime;
	float turnWarpCurrentTime = m_CurrentTime;
	const bool outgoingTurnOnSwitch = switchedThisFrame && playbackWasTurnLike;
	if (outgoingTurnOnSwitch)
	{
		const auto profileIndexIt =
			m_ClipTurnYawProfileIndices.find(playbackClipName);
		if (profileIndexIt != m_ClipTurnYawProfileIndices.end())
		{
			turnWarpProfileIndex = profileIndexIt->second;
			if (turnWarpProfileIndex >= 0 &&
				turnWarpProfileIndex < static_cast<int>(m_TurnYawProfiles.size()))
			{
				turnWarpProfile = &m_TurnYawProfiles[turnWarpProfileIndex];
			}
		}
		turnWarpCurrentTime = outgoingPlaybackTime;
	}
	else if (!switchedThisFrame && activeSample->turnLike)
	{
		turnWarpProfile = ResolveTurnYawProfile(*activeSample);
		turnWarpProfileIndex = activeSample->turnYawProfileIndex;
	}
	const bool turnWarpFrame =
		outPayload.rootMotion.valid && trajectory && trajectory->valid &&
		(activeSample->turnLike || outgoingTurnOnSwitch) &&
		!isMoving && !isAirborne && (!switchedThisFrame || outgoingTurnOnSwitch);
	const bool steeringFrame =
		outPayload.rootMotion.valid && trajectory && trajectory->valid &&
		isMoving && !switchedThisFrame;
	const VansRootYawCorrectionOwner rootYawCorrectionOwner = turnWarpFrame
		? VansRootYawCorrectionOwner::TurnInPlace
		: (steeringFrame
			? VansRootYawCorrectionOwner::Steering
			: VansRootYawCorrectionOwner::None);
	if (rootYawCorrectionOwner == VansRootYawCorrectionOwner::TurnInPlace)
	{
		m_RootMotionSteering.Reset();
		if (!m_Settings.turnInPlaceWarping.enabled)
		{
			m_TurnInPlaceWarping.Reset();
			m_DebugData.turnWarpDisableReason = "Disabled";
		}
		else if (!m_TurnWarpRootRotationAuthoritative)
		{
			m_TurnInPlaceWarping.Reset();
			m_DebugData.turnWarpDisableReason = "RootRotationNotAuthoritative";
		}
		else if (turnWarpProfile)
		{
			const float playbackRate = (std::max)(m_CurrentPlaybackRate, kEpsilon);
			const float remainingMotionTime =
				turnWarpProfile->RemainingMotionTime(turnWarpPreviousTime) / playbackRate;
			const float predictionTime = (std::min)(
				(std::max)(0.0f, m_Settings.turnInPlaceWarping.maxTargetPredictionTime),
				remainingMotionTime);
			const float targetFacingYaw = PredictTurnWarpTargetFacingYaw(
				*trajectory, predictionTime);
			float targetDelta = std::remainder(
				targetFacingYaw - trajectory->currentFacingYaw, 360.0f);
			if (std::abs(targetDelta) >= 170.0f &&
				std::abs(trajectory->desiredFacingYawRate) >
					m_Settings.facingTurnExitYawRateDegreesPerSecond)
			{
				targetDelta = std::copysign(
					std::abs(targetDelta), trajectory->desiredFacingYawRate);
			}
			const float remainingClipTime = (std::max)(
				0.0f, turnWarpProfile->durationSeconds - turnWarpPreviousTime) / playbackRate;
			const TurnInPlaceWarpingResult turnWarp = m_TurnInPlaceWarping.Apply(
				deltaTime,
				outPayload.rootMotion.sourceClipId,
				turnWarpCurrentTime,
				targetDelta,
				turnWarpProfile->RemainingYaw(turnWarpPreviousTime),
				remainingClipTime,
				outPayload.rootMotion.rotation);
			m_DebugData.turnWarpActive = turnWarp.active;
			m_DebugData.turnWarpLimited = turnWarp.limited;
			m_DebugData.turnWarpNeedsReplan = turnWarp.needsReplan;
			m_DebugData.turnWarpDisableReason = turnWarp.reason;
			m_DebugData.turnWarpReplanReason = turnWarp.needsReplan
				? (turnWarp.reason == "WrongDirection"
					? "TargetChangedReplan" : "ResidualReplan")
				: "";
			m_DebugData.turnWarpTargetDeltaDegrees =
				turnWarp.targetDeltaDegrees;
			m_DebugData.turnWarpAuthoredRemainingYawDegrees =
				turnWarp.authoredRemainingYawDegrees;
			m_DebugData.turnWarpScaleRatio = turnWarp.scaleRatio;
			m_DebugData.turnWarpResidualDegrees = turnWarp.residualDegrees;
			m_DebugData.turnWarpAppliedFrameCorrectionDegrees =
				turnWarp.appliedScaleCorrectionDegrees +
				turnWarp.appliedAdditiveCorrectionDegrees;
			m_DebugData.turnWarpAccumulatedAdditiveDegrees =
				turnWarp.accumulatedAdditiveCorrectionDegrees;
			m_DebugData.turnWarpEndpointCost = turnWarp.endpointCost;
			m_DebugData.turnWarpMotionEndTimeSeconds =
				turnWarpProfile->motionEndTimeSeconds;
			m_DebugData.turnWarpProfileIndex =
				turnWarpProfileIndex;
			if (turnWarp.needsReplan)
				m_TimeSinceSearch = (std::max)(
					m_TimeSinceSearch, m_Settings.searchThrottle);
		}
		else
		{
			m_TurnInPlaceWarping.Reset();
			m_DebugData.turnWarpDisableReason = "MissingYawProfile";
		}
	}
	else
	{
		m_TurnInPlaceWarping.Reset();
		if (switchedThisFrame)
			m_DebugData.turnWarpDisableReason = "SwitchFrame";
		else if (isMoving)
			m_DebugData.turnWarpDisableReason = "Moving";
		else if (isAirborne)
			m_DebugData.turnWarpDisableReason = "Airborne";
		else if (!activeSample->turnLike)
			m_DebugData.turnWarpDisableReason = "NotTurn";
	}

	if (rootYawCorrectionOwner == VansRootYawCorrectionOwner::Steering)
	{
		const float predictionTime = (std::max)(
			m_Settings.steering.predictionTime, 0.0001f);
		const float targetFacingYaw = SampleTrajectoryFacingYaw(
			*trajectory, predictionTime);

		float authoredFutureYaw = 0.0f;
		VansAnimationSampleRequest steeringRequest;
		steeringRequest.previousTime = m_CurrentTime;
		steeringRequest.currentTime = m_CurrentTime +
			predictionTime * m_CurrentPlaybackRate;
		steeringRequest.startTime = 0.0f;
		steeringRequest.endTime = activeClipIt->second.duration;
		steeringRequest.loop = activeSample->loopLike;
		steeringRequest.rootMotionBoneIndex = m_Rig.trajectoryRoot;
		steeringRequest.sourceNodeId = request.sourceNodeId;
		VansPosePayload steeringPayload;
		if (VansAnimationSampler::Sample(
			activeClipIt->second, skeleton, steeringRequest, steeringPayload) &&
			steeringPayload.rootMotion.valid)
		{
			authoredFutureYaw =
				ExtractRootMotionYawDegrees(steeringPayload.rootMotion.rotation);
		}
		const float plannedMovementSpeed = glm::length(glm::vec2(
			trajectory->plannedVelocityWorld.x,
			trajectory->plannedVelocityWorld.z));
		const float desiredMovementSpeed = glm::length(glm::vec2(
			trajectory->desiredVelocityWorld.x,
			trajectory->desiredVelocityWorld.z));
		const float movementSpeed = (std::max)(
			plannedMovementSpeed, desiredMovementSpeed);
		const RootMotionSteeringResult steering = m_RootMotionSteering.Apply(
			deltaTime,
			movementSpeed,
			trajectory->currentFacingYaw,
			targetFacingYaw,
			authoredFutureYaw,
			outPayload.rootMotion.rotation);
		m_DebugData.steeringTargetFacingDeltaDegrees =
			steering.targetFacingDeltaDegrees;
		m_DebugData.steeringAuthoredFacingDeltaDegrees =
			steering.authoredFacingDeltaDegrees;
		m_DebugData.steeringRequestedCorrectionDegrees =
			steering.requestedCorrectionDegrees;
		m_DebugData.steeringAppliedCorrectionDegrees =
			steering.appliedCorrectionDegrees;
		m_DebugData.steeringAppliedYawRateDegreesPerSecond =
			steering.appliedYawRateDegreesPerSecond;
		m_DebugData.steeringActive = steering.active;
		m_DebugData.steeringLimited = steering.limited;
	}
	else if (!isMoving)
	{
		m_RootMotionSteering.Reset();
	}
	if (outPayload.rootMotion.valid)
	{
		m_DebugData.appliedRootYawDeltaDegrees =
			ExtractRootMotionYawDegrees(outPayload.rootMotion.rotation);
	}
	// 每帧由上面的单一 owner 选择决定 Steering 或 TurnWarp。两者拥有独立
	// 状态是因为适用场景不同，但不能在同一 Root Motion delta 上叠加。
	assert(!(m_DebugData.turnWarpActive && m_DebugData.steeringActive));
	outPayload.valid = outPayload.localPose.size() == skeleton.bones.size();
	// 切换帧的 Root Motion Payload 来自源片段。Hybrid 的权威选择也必须
	// 跟随同一源语义，否则 Turn -> Idle 的最后一小段端点修正会被误用 loop
	// 权重消费，破坏一次收敛保证。
	m_PrefersRootMotionThisFrame =
		activeSample->transitionLike || activeSample->turnLike || outgoingTurnOnSwitch;
	m_PreviousOutputLocalPose = m_LastOutputLocalPose;
	m_LastOutputLocalPose = outputLocalPose;

	m_DebugData.usedThisFrame = true;
	m_DebugData.databaseReady = true;
	m_DebugData.rigReady = m_Rig.IsValid();
	m_DebugData.sampleCount = static_cast<int>(m_Samples.size());
	m_DebugData.switches = m_SwitchCount;
	m_DebugData.activeClip = activeSample->clipName;
	m_DebugData.activeTime = m_CurrentTime;
	const glm::vec3 selectedVelocityAnimation(
		activeSample->rawFeature[kTrajectoryVelocityBegin],
		activeSample->rawFeature[kTrajectoryVelocityBegin + 1],
		0.0f);
	const float animationToWorldScale = 1.0f /
		(std::max)(m_Settings.worldToAnimationScale, kEpsilon);
	m_DebugData.activeClipVelocityWorld = Vans::AnimationToWorldPlanar(
		selectedVelocityAnimation * animationToWorldScale,
		trajectory && trajectory->valid ? trajectory->currentFacingYaw : 0.0f);
	if (outPayload.rootMotion.valid && deltaTime > kEpsilon)
	{
		m_DebugData.appliedRootMotionVelocityWorld = Vans::AnimationToWorldPlanar(
			outPayload.rootMotion.translation *
				(m_Settings.motionModel.rootMotionToWorldScale / deltaTime),
			trajectory && trajectory->valid ? trajectory->currentFacingYaw : 0.0f);
	}
	return true;
}
