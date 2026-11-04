#pragma once

#include "EditorMathDTOs.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Vans::EditorAPI
{
	struct VansAIBlackboardDebugEntry
	{
		std::string name;
		std::string type;
		std::string value;
		std::string lastWriter;
	};

	struct VansAIAgentDebugState
	{
		std::string entityGuid;
		std::string entityName;
		bool initialized = false;
		std::string behaviorName;
		std::string currentState;
		std::string targetGuid;
		std::string targetName;
		bool rawTargetVisible = false;
		bool targetVisible = false;
		bool movementBlocked = false;
		float commandedSpeed = 0.0f;
		std::string pathStatus;
		std::string pathFailure;
		std::string pathDiagnostic;
		std::string lastPathRequestReason;
		std::size_t waypointCount = 0;
		std::size_t waypointIndex = 0;
		bool hasPatrolDestination = false;
		Vec3 patrolDestination;
		bool lineOfSightTested = false;
		bool lineOfSightBlocked = false;
		Vec3 lineOfSightOrigin;
		Vec3 lineOfSightTarget;
		std::string lineOfSightHit;
		std::size_t totalBlackboardEntries = 0;
		bool blackboardTruncated = false;
		std::vector<VansAIBlackboardDebugEntry> blackboard;
		std::string diagnostic;
	};

	struct VansAIDiagnosticsSnapshot
	{
		bool available = false;
		std::size_t totalAgents = 0;
		bool truncated = false;
		std::vector<VansAIAgentDebugState> agents;
	};

}
