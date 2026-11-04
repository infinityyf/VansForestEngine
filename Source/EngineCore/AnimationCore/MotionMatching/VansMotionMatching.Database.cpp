#include "VansMotionMatching.h"
#include "VansMotionMatchingInternal.h"
#include "../../Util/VansLog.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

using namespace VansGraphics;
using namespace VansGraphics::MotionMatchingDetail;

namespace
{
	float SmoothStep(float edge0, float edge1, float value)
	{
		if (edge1 <= edge0 + kEpsilon)
			return value >= edge1 ? 1.0f : 0.0f;
		const float x = glm::clamp((value - edge0) / (edge1 - edge0), 0.0f, 1.0f);
		return x * x * (3.0f - 2.0f * x);
	}

	bool ContainsAnyToken(const std::string& text, const std::vector<std::string>& tokens)
	{
		if (tokens.empty())
			return false;
		const std::string loweredText = ToLower(text);
		for (const std::string& token : tokens)
		{
			if (!token.empty() && loweredText.find(ToLower(token)) != std::string::npos)
				return true;
		}
		return false;
	}

	bool EndsWithToken(const std::string& text, const std::string& suffix)
	{
		return text.size() >= suffix.size() &&
			text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
	}

	std::vector<std::string> MergeTokens(const std::vector<std::string>& a,
	                                     const std::vector<std::string>& b)
	{
		std::vector<std::string> merged = a;
		merged.insert(merged.end(), b.begin(), b.end());
		return merged;
	}

	bool ShouldIncludeAutoDatabaseClip(
		const std::string& clipName,
		const std::vector<std::string>& includeTokens,
		const std::vector<std::string>& excludeTokens)
	{
		if (!includeTokens.empty() && !ContainsAnyToken(clipName, includeTokens))
			return false;
		if (ContainsAnyToken(clipName, excludeTokens))
			return false;
		return true;
	}

	std::string InferAutoDatabasePhase(const std::string& clipName)
	{
		const std::string name = ToLower(clipName);
		if (name.find("start") != std::string::npos)
			return "Start";
		if (name.find("stop") != std::string::npos)
			return "Stop";
		if (name.find("pivot") != std::string::npos)
			return "Pivot";
		if (name.find("turn") != std::string::npos)
			return "Turn";
		if (name.find("transition") != std::string::npos)
			return "Transition";
		if (name.find("to") != std::string::npos)
			return "Transition";
		if (name.find("idle") != std::string::npos)
			return "Idle";
		return "Move";
	}

	bool InferAutoDatabaseLoop(const std::string& clipName)
	{
		const std::string name = ToLower(clipName);
		const std::string phase = InferAutoDatabasePhase(clipName);
		const std::string loweredPhase = ToLower(phase);
		if (loweredPhase == "start" ||
		    loweredPhase == "stop" ||
		    loweredPhase == "pivot" ||
		    loweredPhase == "turn" ||
		    loweredPhase == "transition")
		{
			return false;
		}
		return name.find("loop") != std::string::npos ||
			name.find("idle") != std::string::npos ||
			name.find("walk") != std::string::npos ||
			name.find("run") != std::string::npos ||
			name.find("sprint") != std::string::npos ||
			name.find("crouch") != std::string::npos;
	}

	int InferAutoMoveStateFromName(const std::string& name,
	                               const MotionMatchingStateSemantics& states)
	{
		const std::string lowered = ToLower(name);
		if (lowered.find("sprint") != std::string::npos)
			return 3;
		if (lowered.find("run") != std::string::npos)
			return 2;
		if (lowered.find("walk") != std::string::npos)
			return 1;
		if (lowered.find("crouch") != std::string::npos)
			return states.crouchState;
		return states.idleState;
	}

	void InferAutoMoveStateTransition(const std::string& clipName,
	                                  const std::string& phase,
	                                  const MotionMatchingStateSemantics& states,
	                                  int& sourceMoveState,
	                                  int& targetMoveState)
	{
		const std::string lowered = ToLower(clipName);
		const std::string loweredPhase = ToLower(phase);
		const size_t toPos = lowered.find("to");
		if (toPos != std::string::npos && toPos > 0 && toPos + 2 < lowered.size())
		{
			sourceMoveState = InferAutoMoveStateFromName(lowered.substr(0, toPos), states);
			targetMoveState = InferAutoMoveStateFromName(lowered.substr(toPos + 2), states);
			return;
		}

		targetMoveState = InferAutoMoveStateFromName(lowered, states);
		sourceMoveState = targetMoveState;
		if (loweredPhase == "idle")
		{
			if (lowered.find("crouch") == std::string::npos)
				targetMoveState = states.idleState;
			sourceMoveState = targetMoveState;
		}
		else if (loweredPhase == "start")
		{
			sourceMoveState = targetMoveState == states.crouchState ? states.crouchState : states.idleState;
		}
		else if (loweredPhase == "stop")
		{
			sourceMoveState = targetMoveState;
			targetMoveState = sourceMoveState == states.crouchState ? states.crouchState : states.idleState;
		}
	}

	int InferAutoDirectionBucket(const std::string& clipName)
	{
		const std::string name = ToLower(clipName);
		auto hasDirectionToken = [&](const std::string& token) -> bool
		{
			return name.find("_" + token + "_") != std::string::npos ||
				EndsWithToken(name, "_" + token);
		};
		if (hasDirectionToken("fl")) return 1;
		if (hasDirectionToken("l")) return 2;
		if (hasDirectionToken("bl")) return 3;
		if (hasDirectionToken("b")) return 4;
		if (hasDirectionToken("br")) return 5;
		if (hasDirectionToken("r")) return 6;
		if (hasDirectionToken("fr")) return 7;
		if (hasDirectionToken("f")) return 0;
		return -1;
	}

	int DirectionTokenToBucket(const std::string& token)
	{
		if (token == "f") return 0;
		if (token == "fl") return 1;
		if (token == "l" || token == "ll") return 2;
		if (token == "bl") return 3;
		if (token == "b") return 4;
		if (token == "br") return 5;
		if (token == "r" || token == "rr") return 6;
		if (token == "fr") return 7;
		// UE 的 strafing 命名区分领先脚：LR/RL 仍分别代表左/右方向。
		if (token == "lr") return 2;
		if (token == "rl") return 6;
		return -1;
	}

	void InferAutoPivotDirectionBuckets(
		const std::string& clipName, MotionMatchingDatabaseClip& clip)
	{
		const std::string name = ToLower(clipName);
		const size_t pivot = name.find("pivot_");
		if (pivot == std::string::npos)
			return;
		const size_t sourceBegin = pivot + 6;
		const size_t sourceEnd = name.find('_', sourceBegin);
		if (sourceEnd == std::string::npos)
			return;
		const size_t targetEnd = name.find('_', sourceEnd + 1);
		const std::string source = name.substr(
			sourceBegin, sourceEnd - sourceBegin);
		const std::string target = name.substr(
			sourceEnd + 1,
			(targetEnd == std::string::npos ? name.size() : targetEnd) - sourceEnd - 1);
		if (clip.sourceDirectionBucket < 0)
			clip.sourceDirectionBucket = DirectionTokenToBucket(source);
		if (clip.directionBucket < 0)
			clip.directionBucket = DirectionTokenToBucket(target);
	}

	void InferAutoTurnMetadata(const std::string& clipName, MotionMatchingDatabaseClip& clip)
	{
		const std::string name = ToLower(clipName);
		if (name.find("turn") == std::string::npos)
			return;

		if (name.find("_l_") != std::string::npos)
			clip.turnDirectionSign = 1;
		else if (name.find("_r_") != std::string::npos)
			clip.turnDirectionSign = -1;

		if (name.find("180") != std::string::npos)
			clip.turnBucketDelta = 4;
		else if (name.find("135") != std::string::npos)
			clip.turnBucketDelta = 3;
		else if (name.find("090") != std::string::npos || name.find("_90") != std::string::npos)
			clip.turnBucketDelta = 2;
		else if (name.find("045") != std::string::npos || name.find("_45") != std::string::npos)
			clip.turnBucketDelta = 1;
	}

	void FillAutoDatabaseClipMetadata(MotionMatchingDatabaseClip& databaseClip,
	                                  const MotionMatchingDatabase& database,
	                                  const MotionMatchingSettings& settings)
	{
		if (databaseClip.phase.empty() || ToLower(databaseClip.phase) == "any" || databaseClip.phase == "*")
			databaseClip.phase = InferAutoDatabasePhase(databaseClip.name);
		const std::string effectivePhase = databaseClip.phase.empty() ? database.phase : databaseClip.phase;
		InferAutoMoveStateTransition(
			databaseClip.name,
			effectivePhase,
			settings.states,
			databaseClip.sourceMoveState,
			databaseClip.targetMoveState);
		if (ToLower(effectivePhase) == "pivot")
			InferAutoPivotDirectionBuckets(databaseClip.name, databaseClip);
		else if (databaseClip.directionBucket < 0)
			databaseClip.directionBucket = InferAutoDirectionBucket(databaseClip.name);
		InferAutoTurnMetadata(databaseClip.name, databaseClip);
	}

	int PopulateAutoDatabaseClips(MotionMatchingDatabase& database,
	                              const MotionMatchingSettings& settings,
	                              const std::unordered_map<std::string, VansAnimationClip>& clips)
	{
		if (!database.clips.empty())
		{
			for (MotionMatchingDatabaseClip& databaseClip : database.clips)
				FillAutoDatabaseClipMetadata(databaseClip, database, settings);
			return static_cast<int>(database.clips.size());
		}

		const std::vector<std::string> includeTokens =
			database.includeTokens.empty() ? settings.includeClipTokens : database.includeTokens;
		const std::vector<std::string> excludeTokens =
			MergeTokens(settings.excludeClipTokens, database.excludeTokens);

		for (const auto& [clipName, clip] : clips)
		{
			if (clip.duration <= kEpsilon)
				continue;
			if (!ShouldIncludeAutoDatabaseClip(clipName, includeTokens, excludeTokens))
				continue;
			const std::string inferredPhase = InferAutoDatabasePhase(clipName);
			const std::string databasePhase = ToLower(database.phase);
			if (!databasePhase.empty() && databasePhase != "any" && databasePhase != "*" &&
			    databasePhase != ToLower(inferredPhase))
			{
				continue;
			}

			MotionMatchingDatabaseClip databaseClip;
			databaseClip.name = clipName;
			databaseClip.loop = InferAutoDatabaseLoop(clipName);
			databaseClip.phase = (database.phase.empty() || ToLower(database.phase) == "any" || database.phase == "*")
				? inferredPhase
				: database.phase;
			FillAutoDatabaseClipMetadata(databaseClip, database, settings);
			database.clips.push_back(std::move(databaseClip));
		}

		return static_cast<int>(database.clips.size());
	}

	bool EnsureAutoDatabase(
		MotionMatchingSettings& settings,
		const std::unordered_map<std::string, VansAnimationClip>& clips)
	{
		if (!settings.autoBuild)
			return true;

		if (settings.databases.empty())
		{
			MotionMatchingDatabase database;
			database.name = "AutoPoseSearch";
			database.schema = "Default";
			database.normalizationSet = "Auto";
			database.stance = "Any";
			database.phase = "Any";
			database.enabled = true;
			settings.databases.push_back(std::move(database));
		}

		int generatedClipCount = 0;
		for (MotionMatchingDatabase& database : settings.databases)
			generatedClipCount += PopulateAutoDatabaseClips(database, settings, clips);

		if (generatedClipCount <= 0)
			return false;

		if (settings.selectorRows.empty())
		{
			MotionMatchingSelectorRow row;
			row.name = "Auto";
			row.stance = "Any";
			row.phase = "Any";
			for (const MotionMatchingDatabase& database : settings.databases)
				if (database.enabled)
					row.databases.push_back(database.name);
			settings.selectorRows.push_back(std::move(row));
		}

		VANS_LOG("[MotionMatching] Auto-built PoseSearch database config from clip tokens: clips="
			<< generatedClipCount
			<< " databases=" << settings.databases.size()
			<< " selectorRows=" << settings.selectorRows.size()
			<< " includeTokens=" << settings.includeClipTokens.size()
			<< " excludeTokens=" << settings.excludeClipTokens.size());
		return true;
	}

}

int VansMotionMatchingRuntime::ResolveBoneIndex(const Skeleton& skeleton, const std::string& name) const
{
	if (name.empty())
		return -1;
	return skeleton.FindBoneIndex(name);
}

MotionMatchingResolvedRig VansMotionMatchingRuntime::ResolveRig(const Skeleton& skeleton)
{
	if (m_Settings.rig.HasExplicitMapping())
	{
		MotionMatchingResolvedRig rig;
		const std::string trajectoryRoot = m_Settings.rig.trajectoryRoot.empty()
			? m_Settings.rig.root
			: m_Settings.rig.trajectoryRoot;
		rig.root = ResolveBoneIndex(skeleton, m_Settings.rig.root);
		rig.trajectoryRoot = ResolveBoneIndex(skeleton, trajectoryRoot);
		rig.pelvis = ResolveBoneIndex(skeleton, m_Settings.rig.pelvis);
		rig.leftFoot = ResolveBoneIndex(skeleton, m_Settings.rig.leftFoot);
		rig.rightFoot = ResolveBoneIndex(skeleton, m_Settings.rig.rightFoot);
		rig.head = ResolveBoneIndex(skeleton, m_Settings.rig.head);
		rig.forwardAxis = m_Settings.rig.forwardAxis;
		m_DebugData.rigStatus = "explicit";
		return rig;
	}

	m_DebugData.rigStatus = "missing explicit rig";
	return MotionMatchingResolvedRig{};
}

bool VansMotionMatchingRuntime::ValidateRig(const MotionMatchingResolvedRig& rig, std::string& outReason) const
{
	if (rig.root < 0) { outReason = "missing root"; return false; }
	if (rig.trajectoryRoot < 0) { outReason = "missing trajectory_root"; return false; }
	if (rig.pelvis < 0) { outReason = "missing pelvis"; return false; }
	if (rig.leftFoot < 0) { outReason = "missing left_foot"; return false; }
	if (rig.rightFoot < 0) { outReason = "missing right_foot"; return false; }
	return true;
}

VansMotionMatchingRuntime::FeatureVector VansMotionMatchingRuntime::ExtractDatabaseFeature(
	const VansAnimationClip& clip,
	float time,
	bool loopLike,
	const Skeleton& skeleton,
	const MotionMatchingResolvedRig& rig) const
{
	FeatureVector f{};
	std::vector<VansBoneTransform> local0;
	std::vector<glm::mat4> model0;
	SamplePose(clip, ResolveClipTime(clip, time, loopLike), skeleton, local0);
	if (!BuildModelSpacePose(local0, skeleton, model0))
		return f;

	glm::vec3 loopCycleDelta(0.0f);
	if (loopLike && clip.duration > kEpsilon)
	{
		std::vector<VansBoneTransform> localStart;
		std::vector<glm::mat4> modelStart;
		std::vector<VansBoneTransform> localEnd;
		std::vector<glm::mat4> modelEnd;
		SamplePose(clip, 0.0f, skeleton, localStart);
		SamplePose(clip, clip.duration, skeleton, localEnd);
		if (!BuildModelSpacePose(localStart, skeleton, modelStart)
			|| !BuildModelSpacePose(localEnd, skeleton, modelEnd))
			return f;
		loopCycleDelta = ExtractTranslation(modelEnd[rig.trajectoryRoot]) -
		                 ExtractTranslation(modelStart[rig.trajectoryRoot]);
	}

	auto sampleUnwrappedModel = [&](float absoluteTime,
	                                std::vector<VansBoneTransform>& outLocal,
	                                std::vector<glm::mat4>& outModel) -> bool
	{
		float sampleTime = ResolveClipTime(clip, absoluteTime, loopLike);
		int cycle = 0;
		if (loopLike && clip.duration > kEpsilon)
		{
			const float cycleF = std::floor(absoluteTime / clip.duration);
			cycle = static_cast<int>(cycleF);
			sampleTime = absoluteTime - cycleF * clip.duration;
			if (sampleTime < 0.0f)
			{
				sampleTime += clip.duration;
				--cycle;
			}
			if (sampleTime >= clip.duration)
				sampleTime = 0.0f;
		}

		SamplePose(clip, sampleTime, skeleton, outLocal);
		if (!BuildModelSpacePose(outLocal, skeleton, outModel))
			return false;
		if (cycle != 0)
		{
			const glm::vec3 offset = loopCycleDelta * static_cast<float>(cycle);
			for (glm::mat4& model : outModel)
				model[3] += glm::vec4(offset, 0.0f);
		}
		return true;
	};

	const glm::mat4 rootModel0 = model0[rig.root];
	const glm::vec3 trajectoryRoot0 = ExtractTranslation(model0[rig.trajectoryRoot]);
	int offset = 0;

	for (float futureTime : m_Settings.schema.futureTimes)
	{
		std::vector<VansBoneTransform> localFuture;
		std::vector<glm::mat4> modelFuture;
		if (!sampleUnwrappedModel(time + futureTime, localFuture, modelFuture))
			return f;

		const glm::vec3 futureRoot = ExtractTranslation(modelFuture[rig.trajectoryRoot]);
		const glm::vec3 deltaRoot = TransformVectorToRootSpace(rootModel0, futureRoot - trajectoryRoot0);
		f[offset++] = deltaRoot.x;
		f[offset++] = deltaRoot.y;
	}

	for (float futureTime : m_Settings.schema.futureTimes)
	{
		constexpr float velocityWindow = 1.0f / 30.0f;
		std::vector<VansBoneTransform> localBefore;
		std::vector<glm::mat4> modelBefore;
		std::vector<VansBoneTransform> localAfter;
		std::vector<glm::mat4> modelAfter;
		if (!sampleUnwrappedModel(time + futureTime - velocityWindow, localBefore, modelBefore)
			|| !sampleUnwrappedModel(time + futureTime + velocityWindow, localAfter, modelAfter))
			return f;
		const glm::vec3 beforeRoot = ExtractTranslation(modelBefore[rig.trajectoryRoot]);
		const glm::vec3 afterRoot = ExtractTranslation(modelAfter[rig.trajectoryRoot]);
		const glm::vec3 velocityRoot = TransformVectorToRootSpace(
			rootModel0, (afterRoot - beforeRoot) / (2.0f * velocityWindow));
		f[offset++] = velocityRoot.x;
		f[offset++] = velocityRoot.y;
	}

	for (float futureTime : m_Settings.schema.futureTimes)
	{
		std::vector<VansBoneTransform> localFuture;
		std::vector<glm::mat4> modelFuture;
		if (!sampleUnwrappedModel(time + futureTime, localFuture, modelFuture))
			return f;

		// Facing and travel direction are independent PoseSearch channels. A
		// strafe clip can move left while continuing to face forward, while a
		// turn-in-place clip has no translation but changes facing substantially.
		const glm::vec3 futureForward = ExtractRootForward(modelFuture[rig.root], rig);
		const glm::vec3 relativeForward = TransformVectorToRootSpace(rootModel0, futureForward);
		const float facing = SignedPlanarAngleFromForward(relativeForward, rig.forwardAxis);
		f[offset++] = std::sin(facing);
		f[offset++] = std::cos(facing);
	}

	const float velocityDt = 0.10f;
	std::vector<VansBoneTransform> localPrev;
	std::vector<glm::mat4> modelPrev;
	std::vector<VansBoneTransform> localNext;
	std::vector<glm::mat4> modelNext;
	if (!sampleUnwrappedModel(time - velocityDt, localPrev, modelPrev)
		|| !sampleUnwrappedModel(time + velocityDt, localNext, modelNext))
		return f;

	const glm::vec3 pelvis0 = ExtractTranslation(model0[rig.pelvis]);
	const glm::vec3 leftFoot0 = ExtractTranslation(model0[rig.leftFoot]);
	const glm::vec3 rightFoot0 = ExtractTranslation(model0[rig.rightFoot]);
	const glm::vec3 head0 = rig.head >= 0 ? ExtractTranslation(model0[rig.head]) : pelvis0;

	const glm::vec3 leftFootRel = TransformPointToRootSpace(rootModel0, leftFoot0);
	const glm::vec3 rightFootRel = TransformPointToRootSpace(rootModel0, rightFoot0);
	const glm::vec3 leftFootVel = TransformVectorToRootSpace(rootModel0,
		(ExtractTranslation(modelNext[rig.leftFoot]) - ExtractTranslation(modelPrev[rig.leftFoot])) / (2.0f * velocityDt));
	const glm::vec3 rightFootVel = TransformVectorToRootSpace(rootModel0,
		(ExtractTranslation(modelNext[rig.rightFoot]) - ExtractTranslation(modelPrev[rig.rightFoot])) / (2.0f * velocityDt));
	const glm::vec3 pelvisVel = TransformVectorToRootSpace(rootModel0,
		(ExtractTranslation(modelNext[rig.pelvis]) - ExtractTranslation(modelPrev[rig.pelvis])) / (2.0f * velocityDt));
	const float legScale = (std::max)(
		0.01f,
		0.5f * (glm::distance(pelvis0, leftFoot0) + glm::distance(pelvis0, rightFoot0)));
	const float contactReleaseSpeed = legScale * 0.65f;
	const float contactPlantSpeed = legScale * 0.15f;

	WriteVec3(f, offset, leftFootRel);
	WriteVec3(f, offset, rightFootRel);
	WriteVec3(f, offset, leftFootVel);
	WriteVec3(f, offset, rightFootVel);
	WriteVec3(f, offset, pelvisVel);
	f[offset++] = head0.z - pelvis0.z;
	f[offset++] = 1.0f - SmoothStep(contactPlantSpeed, contactReleaseSpeed, glm::length(leftFootVel));
	f[offset++] = 1.0f - SmoothStep(contactPlantSpeed, contactReleaseSpeed, glm::length(rightFootVel));
	return f;
}

void VansMotionMatchingRuntime::BuildFootContactPhases(const std::vector<int>& clipSampleIndices)
{
	if (clipSampleIndices.empty())
		return;

	const Sample& firstSample = m_Samples[clipSampleIndices.front()];
	if (firstSample.idleLike)
	{
		// Idle clips are a stable two-foot support pose.  Treating tiny mocap
		// noise as a gait phase makes one foot randomly unlock while standing.
		for (const int sampleIndex : clipSampleIndices)
		{
			Sample& sample = m_Samples[sampleIndex];
			sample.rawFeature[kContactBegin] = 1.0f;
			sample.rawFeature[kContactBegin + 1] = 1.0f;
			sample.feature = sample.rawFeature;
		}
		return;
	}

	const float fullFraction = glm::clamp(m_Settings.contactHeightFullFraction, 0.0f, 0.95f);
	const float fadeFraction = glm::clamp(
		(std::max)(m_Settings.contactHeightFadeFraction, fullFraction + 0.01f),
		fullFraction + 0.01f,
		1.0f);
	const float velocityFloor = glm::clamp(m_Settings.contactVelocityConfidenceFloor, 0.55f, 1.0f);

	const auto buildFootPhase = [&](int heightChannel, int contactChannel)
	{
		float minHeight = std::numeric_limits<float>::max();
		float maxHeight = std::numeric_limits<float>::lowest();
		for (const int sampleIndex : clipSampleIndices)
		{
			const float height = m_Samples[sampleIndex].rawFeature[heightChannel];
			minHeight = (std::min)(minHeight, height);
			maxHeight = (std::max)(maxHeight, height);
		}

		const float heightSpan = (std::max)(maxHeight - minHeight, kEpsilon);
		const float fullHeight = minHeight + heightSpan * fullFraction;
		const float fadeHeight = minHeight + heightSpan * fadeFraction;
		for (const int sampleIndex : clipSampleIndices)
		{
			Sample& sample = m_Samples[sampleIndex];
			const float heightWeight = 1.0f - SmoothStep(
				fullHeight, fadeHeight, sample.rawFeature[heightChannel]);
			const float velocityConfidence = glm::clamp(
				sample.rawFeature[contactChannel], 0.0f, 1.0f);
			// Height defines the gait phase.  Velocity can strengthen confidence,
			// but cannot erase an otherwise valid low-foot contact.
			sample.rawFeature[contactChannel] = heightWeight * glm::mix(
				velocityFloor, 1.0f, velocityConfidence);
			sample.feature = sample.rawFeature;
		}
	};

	buildFootPhase(kPoseBegin + 2, kContactBegin);
	buildFootPhase(kPoseBegin + 5, kContactBegin + 1);
}

bool VansMotionMatchingRuntime::BuildDatabase(const std::unordered_map<std::string, VansAnimationClip>& clips,
                                              const Skeleton& skeleton)
{
	const auto buildStarted = std::chrono::steady_clock::now();
	m_Samples.clear();
	m_ClipSampleIndices.clear();
	m_TurnYawProfiles.clear();
	m_ClipTurnYawProfileIndices.clear();
	m_DebugData.topCandidates.clear();
	m_DebugData.databaseReady = false;
	m_DebugData.rigReady = false;
	if (clips.empty() || skeleton.bones.empty())
		return false;

	m_Rig = ResolveRig(skeleton);
	std::string rigReason;
	if (!ValidateRig(m_Rig, rigReason))
	{
		m_DebugData.rigStatus = "Rig error: " + rigReason;
		VANS_LOG_WARN("[MotionMatching] Cannot build database: " << rigReason);
		return false;
	}
	if (m_Rig.head < 0)
		VANS_LOG_WARN("[MotionMatching] Head bone not found; height feature will be 0.");
	m_DebugData.rigReady = true;
	EnsureAutoDatabase(m_Settings, clips);
	if (m_Settings.databases.empty())
	{
		VANS_LOG_WARN("[MotionMatching] Cannot build database: no explicit PoseSearch databases configured.");
		return false;
	}

	int includedClipCount = 0;
	const float sampleStep = 1.0f / (std::max)(1.0f, m_Settings.sampleRate);
	for (int databaseIndex = 0; databaseIndex < static_cast<int>(m_Settings.databases.size()); ++databaseIndex)
	{
		const MotionMatchingDatabase& database = m_Settings.databases[databaseIndex];
		if (!database.enabled)
			continue;
		for (const MotionMatchingDatabaseClip& databaseClip : database.clips)
		{
			auto clipIt = clips.find(databaseClip.name);
			if (clipIt == clips.end() || clipIt->second.duration <= kEpsilon)
				continue;

			const VansAnimationClip& clip = clipIt->second;
			const std::string phase = ToLower(
				databaseClip.phase.empty() ? database.phase : databaseClip.phase);
			int turnYawProfileIndex = -1;
			if (m_Settings.turnInPlaceWarping.enabled &&
				phase == "turn" && !databaseClip.loop)
			{
				const auto existingProfile =
					m_ClipTurnYawProfileIndices.find(databaseClip.name);
				if (existingProfile != m_ClipTurnYawProfileIndices.end())
				{
					turnYawProfileIndex = existingProfile->second;
				}
				else
				{
					TurnYawProfile profile;
					if (BuildTurnYawProfile(
						clip,
						skeleton,
						m_Rig.trajectoryRoot,
						(std::max)(60.0f, m_Settings.sampleRate),
						2.0f / (std::max)(1.0f, m_Settings.sampleRate),
						m_Settings.turnInPlaceWarping.rootYawThresholdDegrees,
						profile))
					{
						turnYawProfileIndex = static_cast<int>(m_TurnYawProfiles.size());
						m_TurnYawProfiles.push_back(std::move(profile));
						m_ClipTurnYawProfileIndices.emplace(
							databaseClip.name, turnYawProfileIndex);
						const TurnYawProfile& builtProfile =
							m_TurnYawProfiles[turnYawProfileIndex];
						if (databaseClip.turnBucketDelta > 0)
						{
							const float nominalYaw =
								static_cast<float>(databaseClip.turnBucketDelta * 45) *
								static_cast<float>(databaseClip.turnDirectionSign == 0
									? builtProfile.directionSign : databaseClip.turnDirectionSign);
							if (std::abs(nominalYaw - builtProfile.totalYawDegrees) > 20.0f)
							{
								VANS_LOG_WARN("[MotionMatching] Turn semantic angle differs from root yaw: clip="
									<< databaseClip.name << " nominal=" << nominalYaw
									<< " measured=" << builtProfile.totalYawDegrees);
							}
						}
					}
					else
					{
						VANS_LOG_WARN("[MotionMatching] Turn clip has no valid root yaw profile: "
							<< databaseClip.name);
					}
				}
			}
			const float samplingStart = glm::clamp(databaseClip.samplingStart, 0.0f, clip.duration);
			const float minimumSamplingEnd = (std::min)(
				clip.duration, samplingStart + sampleStep);
			const float defaultSamplingEnd = databaseClip.loop
				? clip.duration
				: glm::clamp(
					clip.duration - (std::max)(0.0f, m_Settings.nonLoopSamplingEndMargin),
					minimumSamplingEnd,
					clip.duration);
			const float samplingEnd = databaseClip.samplingEnd > samplingStart
				? glm::clamp(databaseClip.samplingEnd, samplingStart, clip.duration)
				: defaultSamplingEnd;
			bool contributedSamples = false;
			for (float t = samplingStart; t < samplingEnd; t += sampleStep)
			{
				Sample sample;
				sample.clipName = databaseClip.name;
				sample.duration = clip.duration;
				sample.time = t;
				sample.rawFeature = ExtractDatabaseFeature(clip, t, databaseClip.loop, skeleton, m_Rig);
				sample.feature = sample.rawFeature;
				const float speedHorizon = m_Settings.schema.futureTimes[0];
				if (speedHorizon > kEpsilon)
					sample.trajectorySpeed = glm::length(glm::vec2(sample.rawFeature[0], sample.rawFeature[1])) / speedHorizon;
				sample.loopLike = databaseClip.loop;
				sample.idleLike = phase == "idle";
				sample.startLike = phase == "start";
				sample.stopLike = phase == "stop";
				sample.pivotLike = phase == "pivot";
				sample.turnLike = phase == "turn";
				sample.paceTransitionLike = phase == "transition";
				sample.airLike = phase == "air";
				if (sample.airLike)
				{
					const std::string lowerClipName = ToLower(databaseClip.name);
					sample.airStartLike = lowerClipName.find("jumpstart") != std::string::npos;
					sample.airFallLike = lowerClipName.find("fall") != std::string::npos;
					sample.airLandLike = lowerClipName.find("land") != std::string::npos;
				}
				sample.transitionLike = sample.startLike || sample.stopLike ||
				                        sample.pivotLike || sample.turnLike || sample.paceTransitionLike;
				sample.transitionLike = sample.transitionLike || sample.airLike;
				sample.sourceMoveState = databaseClip.sourceMoveState;
				sample.targetMoveState = databaseClip.targetMoveState;
				sample.sourceDirectionBucket = databaseClip.sourceDirectionBucket;
				sample.directionBucketFromName = databaseClip.directionBucket;
				sample.turnDirectionSign = databaseClip.turnDirectionSign;
				sample.turnBucketDelta = databaseClip.turnBucketDelta;
				sample.turnYawProfileIndex = turnYawProfileIndex;
				sample.databaseIndex = databaseIndex;
				const int sampleIndex = static_cast<int>(m_Samples.size());
				m_Samples.push_back(sample);
				m_ClipSampleIndices[databaseClip.name].push_back(sampleIndex);
				contributedSamples = true;
			}
			if (contributedSamples)
			{
				++includedClipCount;
				BuildFootContactPhases(m_ClipSampleIndices[databaseClip.name]);
			}
		}
	}

	if (m_Samples.size() < 2)
	{
		VANS_LOG_WARN("[MotionMatching] Database build skipped: not enough valid samples.");
		return false;
	}

	m_Mean.fill(0.0f);
	m_Std.fill(0.0f);
	for (const Sample& sample : m_Samples)
		for (int i = 0; i < FeatureDim; ++i)
			m_Mean[i] += sample.rawFeature[i];
	for (float& mean : m_Mean)
		mean /= static_cast<float>(m_Samples.size());
	for (const Sample& sample : m_Samples)
		for (int i = 0; i < FeatureDim; ++i)
		{
			const float d = sample.rawFeature[i] - m_Mean[i];
			m_Std[i] += d * d;
		}
	for (float& stdev : m_Std)
	{
		stdev = std::sqrt(stdev / static_cast<float>(m_Samples.size()));
		if (stdev < kEpsilon)
			stdev = 1.0f;
	}

	for (Sample& sample : m_Samples)
		NormalizeFeature(sample.feature);

	m_DatabaseReady = true;
	m_DatabaseDirty = false;
	m_CurrentSample = 0;
	for (int i = 0; i < static_cast<int>(m_Samples.size()); ++i)
	{
		if (m_Samples[i].loopLike && m_Samples[i].targetMoveState == m_Settings.states.idleState)
		{
			m_CurrentSample = i;
			break;
		}
	}
	m_CurrentTime = m_Samples[m_CurrentSample].time;
	m_InertialState.clear();
	m_LastOutputLocalPose.clear();
	m_PreviousOutputLocalPose.clear();
	m_CurrentTrajectoryVelocityRoot = glm::vec3(0.0f);
	m_LeftFootPlantWeight = 0.0f;
	m_RightFootPlantWeight = 0.0f;
	m_LeftContactOffset = 0.0f;
	m_RightContactOffset = 0.0f;
	m_ContactTransitionActive = false;
	m_CurrentCost = std::numeric_limits<float>::max();
	m_TimeSinceSearch = m_Settings.searchThrottle;
	m_TimeSinceSwitch = m_Settings.minSwitchInterval;
	m_PreviousQueryModelPose.clear();
	m_CurrentLeftFootVelocity = glm::vec3(0.0f);
	m_CurrentRightFootVelocity = glm::vec3(0.0f);
	m_CurrentPelvisVelocity = glm::vec3(0.0f);
	m_HasQueryVelocity = false;
	m_CurrentPlaybackRate = 1.0f;
	m_DebugData.sampleCount = static_cast<int>(m_Samples.size());
	m_DebugData.clipCount = includedClipCount;
	m_DebugData.databaseReady = true;
	const auto buildMilliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now() - buildStarted).count();
	VANS_LOG("[MotionMatching] Built database: samples=" << m_Samples.size()
	         << " clips=" << includedClipCount << " timeMs=" << buildMilliseconds);
	return true;
}

