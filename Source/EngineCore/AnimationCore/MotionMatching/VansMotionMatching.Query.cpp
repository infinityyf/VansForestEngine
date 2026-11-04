#include "VansMotionMatching.h"
#include "VansMotionMatchingInternal.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <limits>

using namespace VansGraphics;
using namespace VansGraphics::MotionMatchingDetail;

namespace
{
	float NormalizeAngle(float angle)
	{
		constexpr float kPi = 3.14159265358979323846f;
		constexpr float kTwoPi = kPi * 2.0f;
		angle = std::fmod(angle + kPi, kTwoPi);
		if (angle < 0.0f)
			angle += kTwoPi;
		return angle - kPi;
	}

	float LerpAngle(float from, float to, float t)
	{
		return from + NormalizeAngle(to - from) * glm::clamp(t, 0.0f, 1.0f);
	}

	int SignedBucketDelta(int fromBucket, int toBucket)
	{
		int delta = (toBucket - fromBucket) & 7;
		if (delta > 4)
			delta -= 8;
		return delta;
	}

}

bool VansMotionMatchingRuntime::IsMovingState(int state) const
{
	return std::find(m_Settings.states.movingStates.begin(), m_Settings.states.movingStates.end(), state) !=
	       m_Settings.states.movingStates.end();
}

bool VansMotionMatchingRuntime::IsMovingPlaybackSample(const Sample& sample) const
{
	// A transition to a moving state is already moving playback. Treating pace
	// transitions as idle makes the next search enter a Start clip instead of the
	// target locomotion loop, adding an entire extra stride behind actor motion.
	return !sample.idleLike && !sample.stopLike && IsMovingState(sample.targetMoveState);
}

bool VansMotionMatchingRuntime::IsPaceTransitionState(int state) const
{
	return std::find(m_Settings.states.paceTransitionStates.begin(), m_Settings.states.paceTransitionStates.end(), state) !=
	       m_Settings.states.paceTransitionStates.end();
}

bool VansMotionMatchingRuntime::IsStanceState(int state) const
{
	return std::find(m_Settings.states.stanceStates.begin(), m_Settings.states.stanceStates.end(), state) !=
	       m_Settings.states.stanceStates.end();
}

int VansMotionMatchingRuntime::ResolveDesiredMoveState(const std::unordered_map<std::string, AnimatorParameter>& parameters) const
{
	const int moveState = ReadMoveStateParam(parameters);
	const bool wantsIdle = m_QueryIntentSpeed01 < m_Settings.states.idleSpeedThreshold ||
	                       moveState == m_Settings.states.idleState;
	if (ReadCrouchingParam(parameters) || moveState == m_Settings.states.crouchState)
		return m_Settings.states.crouchState;
	return wantsIdle ? m_Settings.states.idleState : moveState;
}

int VansMotionMatchingRuntime::ResolveDirectionalFallbackMoveState(int requestedMoveState) const
{
	if (!IsMovingState(requestedMoveState) ||
	    requestedMoveState == m_Settings.states.idleState ||
	    glm::length(glm::vec2(m_QueryDesiredVelocityRoot.x, m_QueryDesiredVelocityRoot.y)) <= kEpsilon)
	{
		return requestedMoveState;
	}

	const bool requestedCrouch = requestedMoveState == m_Settings.states.crouchState;
	const int tolerance = glm::clamp(m_Settings.directionBucketTolerance, 0, 4);
	auto directionBucket = [&](const glm::vec2& direction)
	{
		constexpr float pi = 3.14159265358979323846f;
		glm::vec3 forward3(m_Rig.forwardAxis.x, m_Rig.forwardAxis.y, 0.0f);
		if (glm::length(glm::vec2(forward3.x, forward3.y)) <= kEpsilon)
			forward3 = glm::vec3(0.0f, -1.0f, 0.0f);
		else
			forward3 = glm::normalize(forward3);
		const glm::vec2 forwardAxis(forward3.x, forward3.y);
		const glm::vec2 leftAxis(-forwardAxis.y, forwardAxis.x);
		float angle = std::atan2(glm::dot(direction, leftAxis), glm::dot(direction, forwardAxis));
		constexpr float twoPi = pi * 2.0f;
		angle = std::fmod(angle, twoPi);
		if (angle < 0.0f)
			angle += twoPi;
		return static_cast<int>((angle + pi * 0.125f) / (pi * 0.25f)) & 7;
	};
	const glm::vec3 intentDirectionRoot = BuildIntentDirectionRoot(m_Rig);
	const int desiredBucket = directionBucket(
		glm::vec2(intentDirectionRoot.x, intentDirectionRoot.y));
	auto sampleDirectionBucket = [&](const Sample& sample)
	{
		if (sample.directionBucketFromName >= 0)
			return sample.directionBucketFromName;
		const glm::vec2 direction(sample.rawFeature[4], sample.rawFeature[5]);
		return glm::length(direction) > kEpsilon ? directionBucket(direction) : -1;
	};
	auto databaseMatchesStance = [&](const Sample& sample)
	{
		if (sample.databaseIndex < 0 ||
		    sample.databaseIndex >= static_cast<int>(m_Settings.databases.size()))
			return false;
		const std::string stance = ToLower(m_Settings.databases[sample.databaseIndex].stance);
		const bool databaseCrouch = stance == "crouch";
		if (requestedCrouch)
			return (databaseCrouch || stance.empty() || stance == "any" || stance == "*") &&
			       sample.targetMoveState == m_Settings.states.crouchState;
		return !databaseCrouch && sample.targetMoveState != m_Settings.states.crouchState;
	};
	auto sampleMatchesDirection = [&](const Sample& sample)
	{
		const int bucket = sampleDirectionBucket(sample);
		return bucket < 0 ||
			std::abs(SignedBucketDelta(desiredBucket, bucket)) <= tolerance;
	};

	for (const Sample& sample : m_Samples)
	{
		if (sample.loopLike && sample.targetMoveState == requestedMoveState &&
		    databaseMatchesStance(sample) && sampleMatchesDirection(sample))
		{
			return requestedMoveState;
		}
	}

	// 素材库某个速度档缺少目标方向时，不应停在旧动作末帧。保持同一站姿和
	// 目标方向，从其余移动档中选根速度最接近的循环；CCT 仍只消费该动画的
	// Root Motion，因此不会用错误方向的胶囊位移掩盖素材缺口。
	const float desiredSpeed = glm::length(
		glm::vec2(m_QueryDesiredVelocityRoot.x, m_QueryDesiredVelocityRoot.y));
	int bestState = requestedMoveState;
	float bestSpeedError = std::numeric_limits<float>::max();
	for (const Sample& sample : m_Samples)
	{
		if (!sample.loopLike || !IsMovingState(sample.targetMoveState) ||
		    !databaseMatchesStance(sample) || !sampleMatchesDirection(sample))
		{
			continue;
		}
		const float speedError = std::abs(sample.trajectorySpeed - desiredSpeed);
		if (speedError < bestSpeedError)
		{
			bestSpeedError = speedError;
			bestState = sample.targetMoveState;
		}
	}
	return bestState;
}

void VansMotionMatchingRuntime::ResolveActiveDatabases(
	const std::unordered_map<std::string, AnimatorParameter>& parameters,
	bool forceFinishedTransitionExit)
{
	const int moveState = ReadMoveStateParam(parameters);
	const float speed01 = m_QueryIntentSpeed01;
	const bool wantsIdle = speed01 < m_Settings.states.idleSpeedThreshold || moveState == m_Settings.states.idleState;
	const int desiredMoveState = m_EffectiveMoveState;
	const bool desiredMoving = !wantsIdle;

	const bool currentValid = m_CurrentSample >= 0 && m_CurrentSample < static_cast<int>(m_Samples.size());
	const Sample* currentSample = currentValid ? &m_Samples[m_CurrentSample] : nullptr;
	const int currentMoveState = currentSample ? currentSample->targetMoveState : 0;
	const bool currentMoving = currentSample && IsMovingPlaybackSample(*currentSample);
	const bool startingFromIdle = !currentMoving && desiredMoving;
	const bool stoppingToIdle = currentMoving && !desiredMoving;
	const bool desiredAirborne = ReadAirborneParam(parameters);
	const bool landingFromAir = currentSample && currentSample->airLike && !desiredAirborne;
	const bool changingPace =
		IsPaceTransitionState(currentMoveState) &&
		IsPaceTransitionState(desiredMoveState) &&
		currentMoveState != desiredMoveState;
	const bool changingStance =
		IsStanceState(currentMoveState) &&
		IsStanceState(desiredMoveState) &&
		currentMoveState != desiredMoveState;
	const bool desiredCrouchStance = desiredMoveState == m_Settings.states.crouchState;
	const std::string desiredStance = desiredCrouchStance ? "crouch" : "stand";
	std::string desiredPhase = "Move";
	if (desiredAirborne || landingFromAir)
		desiredPhase = "Air";
	else if (startingFromIdle)
		desiredPhase = "Start";
	else if (stoppingToIdle)
		desiredPhase = "Stop";
	else if (changingPace || changingStance)
		desiredPhase = "Transition";
	else if (m_PivotRequested && m_PivotDatabaseAvailable && currentMoveState == desiredMoveState)
		desiredPhase = "Pivot";
	else if (m_FacingTurnRequested && currentMoveState == desiredMoveState)
		desiredPhase = "Turn";
	else if (!desiredMoving)
		desiredPhase = "Idle";
	if (forceFinishedTransitionExit)
		desiredPhase = desiredMoving ? "Move" : "Idle";

	m_ActiveDatabaseIndices.clear();
	const std::string desiredPhaseLower = ToLower(desiredPhase);
	auto phaseMatches = [&](const std::string& phase)
	{
		const std::string lowered = ToLower(phase);
		// Pivot 是对连续 Move 搜索的语义提示，不是互斥状态。让 Pivot 与
		// Move 同时竞争，轨迹不再需要等一个长 one-shot 播放完才能恢复。
		return lowered.empty() || lowered == "any" || lowered == "*" ||
			lowered == desiredPhaseLower ||
			(desiredPhaseLower == "pivot" && lowered == "move");
	};
	auto addDatabase = [&](int index)
	{
		if (std::find(m_ActiveDatabaseIndices.begin(), m_ActiveDatabaseIndices.end(), index) ==
			m_ActiveDatabaseIndices.end())
		{
			m_ActiveDatabaseIndices.push_back(index);
		}
	};
	for (const MotionMatchingSelectorRow& row : m_Settings.selectorRows)
	{
		const std::string stance = ToLower(row.stance);
		if (!stance.empty() && stance != "any" && stance != "*" && stance != desiredStance)
			continue;
		if (!phaseMatches(row.phase))
			continue;
		if (!row.moveStates.empty() &&
		    std::find(row.moveStates.begin(), row.moveStates.end(), desiredMoveState) == row.moveStates.end())
			continue;

		for (const std::string& databaseName : row.databases)
		{
			const std::string loweredDatabaseName = ToLower(databaseName);
			for (int i = 0; i < static_cast<int>(m_Settings.databases.size()); ++i)
			{
				const MotionMatchingDatabase& database = m_Settings.databases[i];
				if (database.enabled && ToLower(database.name) == loweredDatabaseName)
					addDatabase(i);
			}
		}
	}

	if (m_ActiveDatabaseIndices.empty())
	{
		for (int i = 0; i < static_cast<int>(m_Settings.databases.size()); ++i)
		{
			const MotionMatchingDatabase& database = m_Settings.databases[i];
			if (!database.enabled)
				continue;
			if (ToLower(database.stance) != desiredStance)
				continue;
			if (!phaseMatches(database.phase))
				continue;
			if (!database.moveStates.empty() &&
			    std::find(database.moveStates.begin(), database.moveStates.end(), desiredMoveState) == database.moveStates.end())
				continue;
			addDatabase(i);
		}
	}
}

const TurnYawProfile* VansMotionMatchingRuntime::ResolveTurnYawProfile(
	const Sample& sample) const
{
	if (sample.turnYawProfileIndex < 0 ||
		sample.turnYawProfileIndex >= static_cast<int>(m_TurnYawProfiles.size()))
	{
		return nullptr;
	}
	const TurnYawProfile& profile = m_TurnYawProfiles[sample.turnYawProfileIndex];
	return profile.valid ? &profile : nullptr;
}

float VansMotionMatchingRuntime::SampleTrajectoryFacingYaw(
	const Vans::VansCharacterTrajectory& trajectory,
	float predictionTimeSeconds) const
{
	const float predictionTime = (std::max)(0.0f, predictionTimeSeconds);
	float targetFacingYaw = trajectory.currentFacingYaw;
	float previousFacingYaw = trajectory.currentFacingYaw;
	float previousTime = 0.0f;
	for (const auto& future : trajectory.future)
	{
		if (predictionTime <= future.time)
		{
			const float span = (std::max)(future.time - previousTime, kEpsilon);
			const float alpha = glm::clamp(
				(predictionTime - previousTime) / span, 0.0f, 1.0f);
			return previousFacingYaw + std::remainder(
				future.facingYaw - previousFacingYaw, 360.0f) * alpha;
		}
		targetFacingYaw = future.facingYaw;
		previousFacingYaw = future.facingYaw;
		previousTime = future.time;
	}
	return targetFacingYaw;
}

float VansMotionMatchingRuntime::PredictTurnWarpTargetFacingYaw(
	const Vans::VansCharacterTrajectory& trajectory,
	float predictionTimeSeconds) const
{
	// Pose Search 需要角色的平滑未来轨迹；Turn Warping 需要的是 UE
	// Motion Warping 意义上的目标 Transform 朝向。若把二者混用，剩余时间
	// 接近零时轨迹插值会自动回缩到 currentFacingYaw，导致 Turn 提前结束并
	// 留下需要第二段 Turn 才能修正的确定性误差。
	const float predictionTime = (std::max)(0.0f, predictionTimeSeconds);
	const float targetYawRate = std::isfinite(trajectory.desiredFacingYawRate)
		? trajectory.desiredFacingYawRate : 0.0f;
	return trajectory.desiredFacingYaw + targetYawRate * predictionTime;
}

float VansMotionMatchingRuntime::ResolveTurnTargetDeltaDegrees(
	const Sample& sample,
	const Vans::VansCharacterTrajectory* trajectory) const
{
	if (!trajectory || !trajectory->valid || !trajectory->hasFacing)
		return m_QueryFacingDeltaDegrees;
	const TurnYawProfile* profile = ResolveTurnYawProfile(sample);
	const float remainingMotionTime = profile
		? profile->RemainingMotionTime(sample.time) : 0.0f;
	const float predictionTime = (std::min)(
		(std::max)(0.0f, m_Settings.turnInPlaceWarping.maxTargetPredictionTime),
		remainingMotionTime);
	const float targetFacingYaw = PredictTurnWarpTargetFacingYaw(
		*trajectory, predictionTime);
	float delta = std::remainder(
		targetFacingYaw - trajectory->currentFacingYaw, 360.0f);
	if (std::abs(delta) >= 170.0f &&
		std::abs(trajectory->desiredFacingYawRate) >
			m_Settings.facingTurnExitYawRateDegreesPerSecond)
	{
		delta = std::copysign(std::abs(delta), trajectory->desiredFacingYawRate);
	}
	return delta;
}

bool VansMotionMatchingRuntime::HasPivotDatabaseForState(int moveState) const
{
	for (const MotionMatchingDatabase& database : m_Settings.databases)
	{
		if (!database.enabled)
			continue;
		for (const MotionMatchingDatabaseClip& clip : database.clips)
		{
			const std::string phase = ToLower(clip.phase.empty() ? database.phase : clip.phase);
			if (phase == "pivot" && clip.sourceMoveState == moveState &&
			    clip.targetMoveState == moveState)
			{
				return true;
			}
		}
	}
	return false;
}

VansMotionMatchingRuntime::FeatureVector VansMotionMatchingRuntime::BuildQueryFeature(
	const std::unordered_map<std::string, AnimatorParameter>& parameters,
	const std::vector<VansBoneTransform>& currentLocalPose,
	const Skeleton& skeleton,
	const MotionMatchingResolvedRig& rig,
	const Vans::VansCharacterTrajectory* trajectory) const
{
	FeatureVector f{};
	std::vector<glm::mat4> currentModel;
	if (!BuildModelSpacePose(currentLocalPose, skeleton, currentModel))
		return f;

	const glm::mat4 rootModel = currentModel[rig.root];
	const float speed01 = ReadSpeedParam(parameters);
	const float direction = ReadDirectionParam(parameters);
	const bool airborne = ReadAirborneParam(parameters);
	const int moveState = ReadMoveStateParam(parameters);
	const glm::vec3 desiredVelRoot = BuildDesiredVelocityRoot(parameters, rig);
	const glm::vec2 desiredVelXY(desiredVelRoot.x, desiredVelRoot.y);
	const float currentFacing = 0.0f;
	const float desiredFacing = glm::length(desiredVelXY) > kEpsilon
		? SignedPlanarAngleFromForward(desiredVelRoot, rig.forwardAxis)
		: currentFacing;
	const float blendHorizon = (std::max)(m_Settings.schema.futureTimes.back(), kEpsilon);
	const float response = (std::max)(m_Settings.trajectoryResponsiveness, kEpsilon);
	const glm::vec3 currentTrajectoryVelocity = m_CurrentTrajectoryVelocityRoot;

	auto trajectoryAt = [trajectory](float time)
	{
		Vans::VansCharacterTrajectorySample result;
		if (!trajectory || !trajectory->valid)
			return result;
		Vans::VansCharacterTrajectorySample previous;
		previous.positionWorld = trajectory->originWorld;
		previous.velocityWorld = trajectory->currentVelocityWorld;
		previous.facingYaw = trajectory->currentFacingYaw;
		for (const auto& next : trajectory->future)
		{
			if (time <= next.time)
			{
				const float span = (std::max)(next.time - previous.time, kEpsilon);
				const float alpha = glm::clamp((time - previous.time) / span, 0.0f, 1.0f);
				result.time = time;
				result.positionWorld = glm::mix(previous.positionWorld, next.positionWorld, alpha);
				result.velocityWorld = glm::mix(previous.velocityWorld, next.velocityWorld, alpha);
				result.facingYaw = LerpAngle(previous.facingYaw, next.facingYaw, alpha);
				return result;
			}
			previous = next;
		}
		return previous;
	};

	int offset = 0;
	for (float futureTime : m_Settings.schema.futureTimes)
	{
		glm::vec3 deltaRoot;
		if (trajectory && trajectory->valid)
		{
			const auto sample = trajectoryAt(futureTime);
			deltaRoot = Vans::WorldToAnimationPlanar(
				sample.positionWorld - trajectory->originWorld,
				trajectory->currentFacingYaw) *
				(std::max)(m_Settings.worldToAnimationScale, kEpsilon);
		}
		else
		{
			const float responseIntegral = (1.0f - std::exp(-response * futureTime)) / response;
			deltaRoot = desiredVelRoot * futureTime +
				(currentTrajectoryVelocity - desiredVelRoot) * responseIntegral;
		}
		f[offset++] = deltaRoot.x;
		f[offset++] = deltaRoot.y;
	}
	for (float futureTime : m_Settings.schema.futureTimes)
	{
		glm::vec3 velocityRoot;
		if (trajectory && trajectory->valid)
		{
			const auto sample = trajectoryAt(futureTime);
			velocityRoot = Vans::WorldToAnimationPlanar(
				sample.velocityWorld, trajectory->currentFacingYaw) *
				(std::max)(m_Settings.worldToAnimationScale, kEpsilon);
		}
		else
		{
			velocityRoot = desiredVelRoot +
				(currentTrajectoryVelocity - desiredVelRoot) * std::exp(-response * futureTime);
		}
		f[offset++] = velocityRoot.x;
		f[offset++] = velocityRoot.y;
	}
	for (float futureTime : m_Settings.schema.futureTimes)
	{
		float facing = 0.0f;
		if (trajectory && trajectory->valid)
		{
			const auto sample = trajectoryAt(futureTime);
			facing = glm::radians(std::remainder(
				sample.facingYaw - trajectory->currentFacingYaw, 360.0f));
		}
		else
		{
			const float t = futureTime / blendHorizon;
			facing = LerpAngle(currentFacing, desiredFacing, t);
		}
		f[offset++] = std::sin(facing);
		f[offset++] = std::cos(facing);
	}

	WriteVec3(f, offset, TransformPointToRootSpace(rootModel, ExtractTranslation(currentModel[rig.leftFoot])));
	WriteVec3(f, offset, TransformPointToRootSpace(rootModel, ExtractTranslation(currentModel[rig.rightFoot])));

	glm::vec3 leftVelocity = m_CurrentLeftFootVelocity;
	glm::vec3 rightVelocity = m_CurrentRightFootVelocity;
	if (airborne || moveState == m_Settings.states.airborneState)
	{
		leftVelocity += desiredVelRoot;
		rightVelocity += desiredVelRoot;
	}
	WriteVec3(f, offset, leftVelocity);
	WriteVec3(f, offset, rightVelocity);
	const glm::vec3 pelvisVelocity = m_HasQueryVelocity ? m_CurrentPelvisVelocity : desiredVelRoot;
	WriteVec3(f, offset, pelvisVelocity);

	const glm::vec3 pelvis = ExtractTranslation(currentModel[rig.pelvis]);
	const glm::vec3 head = rig.head >= 0 ? ExtractTranslation(currentModel[rig.head]) : pelvis;
	f[offset++] = head.z - pelvis.z;
	// The current database phase is authoritative during inertialization.  A
	// finite-difference contact test here would see the intentional pose offset
	// decay as foot motion and destabilize the next search.
	f[offset++] = m_LeftFootPlantWeight;
	f[offset++] = m_RightFootPlantWeight;
	return f;
}

void VansMotionMatchingRuntime::NormalizeFeature(FeatureVector& feature) const
{
	for (int i = 0; i < FeatureDim; ++i)
		feature[i] = (feature[i] - m_Mean[i]) / m_Std[i];
}

float VansMotionMatchingRuntime::ComputeCost(const FeatureVector& query,
                                             const FeatureVector& candidate,
                                             float& outTrajectory,
	                                             float& outPose,
	                                             float& outContact) const
{
	outTrajectory = 0.0f;
	outPose = 0.0f;
	for (int d = kTrajectoryBegin; d < kTrajectoryPositionEnd; ++d)
	{
		const float diff = query[d] - candidate[d];
		outTrajectory += diff * diff * m_Settings.trajectoryPositionWeight;
	}
	for (int d = kTrajectoryVelocityBegin; d < kTrajectoryVelocityEnd; ++d)
	{
		const float diff = query[d] - candidate[d];
		outTrajectory += diff * diff * m_Settings.trajectoryVelocityWeight;
	}
	for (int d = kTrajectoryFacingBegin; d < kTrajectoryEnd; ++d)
	{
		const float diff = query[d] - candidate[d];
		outTrajectory += diff * diff * m_Settings.trajectoryFacingWeight;
	}
	for (int d = kPoseBegin; d < kPoseEnd; ++d)
	{
		const float diff = query[d] - candidate[d];
		outPose += diff * diff;
	}
	outTrajectory *= m_Settings.trajectoryWeight;
	outPose *= m_Settings.poseWeight;
	outContact = 0.0f;
	for (int d = kContactBegin; d < kContactEnd; ++d)
	{
		const float diff = query[d] - candidate[d];
		outContact += diff * diff;
	}
	outContact *= m_Settings.contactWeight;
	return outTrajectory + outPose + outContact;
}

bool VansMotionMatchingRuntime::ShouldConsiderSampleForParameters(
	const Sample& sample,
	const std::unordered_map<std::string, AnimatorParameter>& parameters,
	bool forceFinishedTransitionExit) const
{
	if (!m_ActiveDatabaseIndices.empty() &&
	    std::find(m_ActiveDatabaseIndices.begin(), m_ActiveDatabaseIndices.end(), sample.databaseIndex) ==
	    m_ActiveDatabaseIndices.end())
		return false;

	const int moveState = ReadMoveStateParam(parameters);
	const float speed01 = m_QueryIntentSpeed01;
	const bool wantsIdle = speed01 < m_Settings.states.idleSpeedThreshold || moveState == m_Settings.states.idleState;
	const bool currentValid = m_CurrentSample >= 0 && m_CurrentSample < static_cast<int>(m_Samples.size());
	const Sample* currentSample = currentValid ? &m_Samples[m_CurrentSample] : nullptr;
	const int currentMoveState = currentSample ? currentSample->targetMoveState : 0;
	const bool currentSampleOutsideSearchDomain =
		currentSample && !m_ActiveDatabaseIndices.empty() &&
		std::find(m_ActiveDatabaseIndices.begin(), m_ActiveDatabaseIndices.end(),
			currentSample->databaseIndex) == m_ActiveDatabaseIndices.end();
	const int desiredMoveState = m_EffectiveMoveState;
	const bool currentMoving = currentSample && IsMovingPlaybackSample(*currentSample);
	const bool desiredMoving = !wantsIdle;
	const bool desiredAirborne = ReadAirborneParam(parameters);
	const bool startingFromIdle = !currentMoving && desiredMoving;
	const bool stoppingToIdle = currentMoving && !desiredMoving;
	const bool changingPace =
		IsPaceTransitionState(currentMoveState) &&
		IsPaceTransitionState(desiredMoveState) &&
		currentMoveState != desiredMoveState;
	const bool changingStance =
		IsStanceState(currentMoveState) &&
		IsStanceState(desiredMoveState) &&
		currentMoveState != desiredMoveState;
	const glm::vec3 desiredVelRoot = m_QueryDesiredVelocityRoot;
	const glm::vec3 intentDirectionRoot = BuildIntentDirectionRoot(m_Rig);
	const glm::vec2 desiredDir = glm::length(glm::vec2(
		desiredVelRoot.x, desiredVelRoot.y)) > kEpsilon
		? glm::vec2(intentDirectionRoot.x, intentDirectionRoot.y)
		: glm::vec2(0.0f);
	const float desiredDirLen = glm::length(desiredDir);
	glm::vec3 forwardAxis = m_Rig.forwardAxis;
	forwardAxis.z = 0.0f;
	if (glm::length(glm::vec2(forwardAxis.x, forwardAxis.y)) <= kEpsilon)
		forwardAxis = glm::vec3(0.0f, -1.0f, 0.0f);
	else
		forwardAxis = glm::normalize(forwardAxis);
	const glm::vec3 leftAxis(-forwardAxis.y, forwardAxis.x, 0.0f);
	auto directionBucket = [&](const glm::vec2& dir) -> int
	{
		const glm::vec3 dir3(dir.x, dir.y, 0.0f);
		float angle = std::atan2(glm::dot(dir3, leftAxis), glm::dot(dir3, forwardAxis));
		constexpr float kPi = 3.14159265358979323846f;
		constexpr float kTwoPi = kPi * 2.0f;
		angle = std::fmod(angle, kTwoPi);
		if (angle < 0.0f)
			angle += kTwoPi;
		return static_cast<int>((angle + kPi * 0.125f) / (kPi * 0.25f)) & 7;
	};
	auto sampleMatchesDesiredDirection = [&]() -> bool
	{
		if (desiredDirLen <= kEpsilon)
			return true;
		const glm::vec2 sampleDir(sample.rawFeature[4], sample.rawFeature[5]);
		const float sampleDirLen = glm::length(sampleDir);
		if (sampleDirLen <= kEpsilon)
			return true;
		const int delta = std::abs(SignedBucketDelta(directionBucket(desiredDir), directionBucket(sampleDir)));
		return delta <= glm::clamp(m_Settings.directionBucketTolerance, 0, 4);
	};
	auto sampleNameMatchesDesiredDirection = [&]() -> bool
	{
		if (sample.directionBucketFromName < 0 || desiredDirLen <= kEpsilon)
			return sampleMatchesDesiredDirection();
		return std::abs(SignedBucketDelta(directionBucket(desiredDir), sample.directionBucketFromName)) <=
			glm::clamp(m_Settings.directionBucketTolerance, 0, 4);
	};
	auto sampleNameMatchesCurrentDirection = [&]() -> bool
	{
		if (sample.directionBucketFromName < 0 || !currentSample)
			return true;
		if (currentSample->directionBucketFromName >= 0)
			return sample.directionBucketFromName == currentSample->directionBucketFromName;
		const glm::vec2 currentDir(currentSample->rawFeature[4], currentSample->rawFeature[5]);
		if (glm::length(currentDir) <= kEpsilon)
			return true;
		return sample.directionBucketFromName == directionBucket(currentDir);
	};
	// A completed one-shot must hand control back to a stable loop before any
	// further transition is considered. This guarantees forward playback and
	// prevents Pose Search from repeatedly selecting the final frame of the same
	// non-loop clip.
	if (forceFinishedTransitionExit)
		return sample.loopLike &&
		       sample.targetMoveState == desiredMoveState;
	// A selector may intentionally hand an externally completed transition to a
	// stable target database. A currently playing authored transition remains a
	// continuing pose until its own end; otherwise a target loop with a cheaper
	// pose cost would replace the first frame of every Start/Stop/Pace clip.
	if (currentSampleOutsideSearchDomain && sample.loopLike)
	{
		if (currentSample && currentSample->transitionLike && !forceFinishedTransitionExit)
			return false;
		return sample.targetMoveState == desiredMoveState;
	}
	if (sample.airLike)
	{
		// Air clips are selected as a small explicit domain. JumpStart/Fall are
		// valid while airborne; JumpLand is the only legal handoff when the CCT
		// has become grounded again. They must never compete with a grounded loop
		// simply because their pose happens to be cheaper for one frame.
		if (desiredAirborne)
		{
			if (!currentSample || !currentSample->airLike)
				return sample.airStartLike;
			// Do not jump from JumpStart to Fall halfway through the authored
			// takeoff. Once airborne, Fall is a held loop until the CCT reports
			// grounded; it must never restart JumpStart on a cheap pose match.
			if (currentSample->airStartLike && !currentSample->airFallLike &&
				!currentSample->airLandLike &&
				!currentSample->loopLike &&
				m_CurrentTime + 1.0e-4f < currentSample->duration)
				return sample.clipName == currentSample->clipName;
			return sample.airFallLike;
		}
		return currentSample && currentSample->airLike && sample.airLandLike;
	}

	if (sample.transitionLike)
	{
		if (sample.startLike)
			return startingFromIdle && sample.targetMoveState == desiredMoveState && sampleNameMatchesDesiredDirection();
		if (sample.stopLike)
			return stoppingToIdle &&
			       sample.sourceMoveState == currentMoveState &&
			       sample.targetMoveState == desiredMoveState &&
			       sampleNameMatchesCurrentDirection();
		if (sample.pivotLike)
			return (!currentSample || !currentSample->pivotLike) &&
			       m_PivotRequested &&
			       sample.sourceMoveState == currentMoveState &&
			       sample.targetMoveState == desiredMoveState &&
			       currentMoveState == desiredMoveState;
		if (sample.paceTransitionLike)
			return (changingPace || changingStance) &&
			       sample.sourceMoveState == currentMoveState &&
			       sample.targetMoveState == desiredMoveState;
		if (sample.turnLike)
		{
			if (!m_FacingTurnRequested)
				return false;
			if (sample.sourceMoveState != currentMoveState || sample.targetMoveState != desiredMoveState)
				return false;
			if (currentMoveState != desiredMoveState)
				return false;
			const TurnYawProfile* profile = ResolveTurnYawProfile(sample);
			if (m_Settings.turnInPlaceWarping.enabled &&
				m_TurnWarpRootRotationAuthoritative && !profile)
				return false;
			const int measuredDirection = profile ? profile->directionSign : 0;
			const int candidateDirection = sample.turnDirectionSign != 0
				? sample.turnDirectionSign : measuredDirection;
			if (candidateDirection != 0 &&
				candidateDirection != m_FacingTurnDirectionSign)
				return false;
			if (!m_Settings.turnInPlaceWarping.enabled &&
				sample.turnBucketDelta > 0)
			{
				// 未显式启用新能力的项目保持原有离散角度语义：按 45°
				// bucket 选择能覆盖当前误差的最小 Turn。启用后才由真实
				// Root Yaw Profile 的端点可达性替代该硬过滤。
				const int requestedBucket = glm::clamp(
					static_cast<int>(std::ceil(
						(std::max)(0.0f, std::abs(m_QueryFacingDeltaDegrees) - kEpsilon)
						/ 45.0f)),
					1, 4);
				if (sample.turnBucketDelta != requestedBucket)
					return false;
			}
			return true;
		}
		return false;
	}

	if (!sample.loopLike)
		return false;
	// A resolved facing request guarantees that an authored turn exists for the
	// current locomotion state. Keeping ordinary loops in the candidate set can
	// let their lower pose cost suppress the requested root-rotating animation.
	if (m_FacingTurnRequested)
		return false;

	if (startingFromIdle || stoppingToIdle || changingPace || changingStance)
		return false;
	// 普通移动方向由连续轨迹特征决定。方向桶只用于 Pivot 的起点/目标语义，
	// 不能再作为循环动作的硬门槛，否则镜头驱动的轨迹跨桶时会整组候选跳变。
	return sample.targetMoveState == desiredMoveState;
}

VansMotionMatchingRuntime::MatchResult VansMotionMatchingRuntime::FindBestMatch(
	const FeatureVector& query,
	const std::unordered_map<std::string, AnimatorParameter>& parameters,
	const Vans::VansCharacterTrajectory* trajectory,
	bool forceFinishedTransitionExit,
	bool allowReplayCurrentClip)
{
	MatchResult best;
	best.totalCost = std::numeric_limits<float>::max();
	m_DebugData.topCandidates.clear();

	for (int i = 0; i < static_cast<int>(m_Samples.size()); ++i)
	{
		const Sample& sample = m_Samples[i];
		if (!ShouldConsiderSampleForParameters(
			sample, parameters, forceFinishedTransitionExit))
			continue;

		// Continuing the active slice is evaluated explicitly from m_CurrentTime in
		// Update().  Searching another frame of the same clip would be a time
		// teleport, not continuation, and produces the characteristic loop jitter
		// when that frame wins again at the next search tick.
		if (!allowReplayCurrentClip &&
		    m_CurrentSample >= 0 && m_CurrentSample < static_cast<int>(m_Samples.size()) &&
		    sample.clipName == m_Samples[m_CurrentSample].clipName)
		{
			continue;
		}

		float trajectoryCost = 0.0f;
		float pose = 0.0f;
		float contact = 0.0f;
		float total = ComputeCost(query, sample.feature, trajectoryCost, pose, contact);
		float turnEndpointCost = 0.0f;
		if (sample.turnLike && m_Settings.turnInPlaceWarping.enabled &&
			m_TurnWarpRootRotationAuthoritative)
		{
			const TurnYawProfile* profile = ResolveTurnYawProfile(sample);
			if (!profile)
				continue;
			const float targetDelta = ResolveTurnTargetDeltaDegrees(sample, trajectory);
			const TurnInPlaceReachability reachability =
				m_TurnInPlaceWarping.EvaluateCandidate(
					targetDelta,
					profile->RemainingYaw(sample.time),
					(std::max)(0.0f, profile->durationSeconds - sample.time));
			if (!reachability.reachable)
				continue;
			turnEndpointCost = reachability.endpointCost;
			total += turnEndpointCost;
		}

		float bias = 0.0f;
		if (m_CurrentSample >= 0 && m_CurrentSample < static_cast<int>(m_Samples.size()))
		{
			const Sample& current = m_Samples[m_CurrentSample];
			// A loop is useful as the destination of a completed authored transition.
			// Do not reward loop-to-loop switching: that defeats continuation-first
			// playback and causes unnecessary clip churn under a stable query.
			if (sample.loopLike && !current.loopLike)
				bias -= m_Settings.loopBias;
			if (sample.transitionLike && !current.transitionLike)
				bias -= m_Settings.transitionBias;
		}

		MatchResult result;
		result.sampleIndex = i;
		result.trajectoryCost = trajectoryCost;
		result.poseCost = pose;
		result.contactCost = contact;
		result.biasCost = bias;
		result.turnEndpointCost = turnEndpointCost;
		result.totalCost = total + bias;
		PushCandidateDebug(result);
		if (result.totalCost < best.totalCost)
			best = result;
	}

	return best;
}

void VansMotionMatchingRuntime::PushCandidateDebug(const MatchResult& result)
{
	if (result.sampleIndex < 0 || result.sampleIndex >= static_cast<int>(m_Samples.size()))
		return;

	MotionMatchingCandidateDebug item;
	const Sample& sample = m_Samples[result.sampleIndex];
	item.clipName = sample.clipName;
	item.time = sample.time;
	item.totalCost = result.totalCost;
	item.trajectoryCost = result.trajectoryCost;
	item.poseCost = result.poseCost;
	item.contactCost = result.contactCost;
	item.biasCost = result.biasCost;
	item.turnEndpointCost = result.turnEndpointCost;

	auto& list = m_DebugData.topCandidates;
	list.push_back(item);
	std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.totalCost < b.totalCost; });
	const int limit = (std::max)(1, m_Settings.topCandidateCount);
	if (static_cast<int>(list.size()) > limit)
		list.resize(static_cast<size_t>(limit));
}

