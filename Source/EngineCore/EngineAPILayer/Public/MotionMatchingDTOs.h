#pragma once

#include "EditorMathDTOs.h"

#include <cstdint>
#include <string>
#include <vector>

namespace Vans::EditorAPI
{
	struct MotionMatchingDebugVisual
	{
		std::string runtimeNodeName;
		std::string entityGuid;
		bool retargetSource = false;
		Vec3 rootPosition;
		Vec3 actualVelocity;
		Vec3 plannedVelocity;
		Vec3 desiredVelocity;
		Vec3 activeClipVelocity;
		Vec3 selectedCandidateVelocity;
		Vec3 appliedRootMotionVelocity;
		Vec3 rootMotionTargetVelocity;
		Vec3 rootMotionReconciledVelocity;
		Vec3 moveInputLocal;
		Vec3 predictedPivotPosition;
		std::vector<Vec3> historyPositions;
		std::vector<Vec3> futurePositions;
		std::vector<Vec3> futureVelocities;
		std::string activeClip;
		std::string selectedClip;
		float playbackRate = 1.0f;
		float querySpeed = 0.0f;
		float queryDirectionDegrees = 0.0f;
		float directionChangeDegrees = 0.0f;
		float inputDirectionChangeDegrees = 0.0f;
		float facingDeltaDegrees = 0.0f;
		float currentFacingYawDegrees = 0.0f;
		float desiredFacingYawDegrees = 0.0f;
		float desiredFacingYawRateDegreesPerSecond = 0.0f;
		std::string facingTurnState;
		std::string facingTurnGateReason;
		float movementReferenceYaw = 0.0f;
		float movementReferenceYawRate = 0.0f;
		float plannedFacingYaw = 0.0f;
		float steeringTargetFacingDeltaDegrees = 0.0f;
		float steeringAuthoredFacingDeltaDegrees = 0.0f;
		float steeringRequestedCorrectionDegrees = 0.0f;
		float steeringAppliedCorrectionDegrees = 0.0f;
		float steeringAppliedYawRateDegreesPerSecond = 0.0f;
		float rootMotionTargetYawRateDegreesPerSecond = 0.0f;
		float rootMotionReconciledYawRateDegreesPerSecond = 0.0f;
		float authoredRootYawDeltaDegrees = 0.0f;
		float appliedRootYawDeltaDegrees = 0.0f;
		bool steeringActive = false;
		bool steeringLimited = false;
		bool turnWarpActive = false;
		bool turnWarpLimited = false;
		bool turnWarpNeedsReplan = false;
		std::string turnWarpDisableReason;
		std::string turnWarpReplanReason;
		float turnWarpTargetDeltaDegrees = 0.0f;
		float turnWarpAuthoredRemainingYawDegrees = 0.0f;
		float turnWarpScaleRatio = 1.0f;
		float turnWarpResidualDegrees = 0.0f;
		float turnWarpAppliedFrameCorrectionDegrees = 0.0f;
		float turnWarpAccumulatedAdditiveDegrees = 0.0f;
		float turnWarpEndpointCost = 0.0f;
		float turnWarpMotionEndTimeSeconds = 0.0f;
		int turnWarpProfileIndex = -1;
		bool rootMotionReconciliationActive = false;
		float currentCost = 0.0f;
		float trajectoryCost = 0.0f;
		float poseCost = 0.0f;
		float contactCost = 0.0f;
		bool pivotRequested = false;
		bool pivotDatabaseAvailable = false;
		bool hasPredictedPivot = false;
		float predictedPivotTime = 0.0f;
		float motionConsumptionRatio = 1.0f;
		bool movementBlocked = false;
		bool urgentDirectionChange = false;
		int requestedMoveState = 0;
		int effectiveMoveState = 0;
		bool directionalStateFallback = false;
		bool facingTurnRequested = false;
		int switches = 0;
		std::vector<std::string> activeDatabases;
		struct Candidate
		{
			std::string clipName;
			float time = 0.0f;
			float totalCost = 0.0f;
			float trajectoryCost = 0.0f;
			float poseCost = 0.0f;
			float contactCost = 0.0f;
			float biasCost = 0.0f;
			float turnEndpointCost = 0.0f;
		};
		std::vector<Candidate> topCandidates;
	};

	struct MotionMatchingDebugSnapshot
	{
		bool available = false;
		std::vector<MotionMatchingDebugVisual> visuals;
	};

}
