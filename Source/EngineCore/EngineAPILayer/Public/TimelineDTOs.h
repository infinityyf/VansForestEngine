#pragma once


#include <cstdint>
#include <string>
#include <vector>

namespace Vans::EditorAPI
{
	struct TimelinePayloadFieldInfo
	{
		std::string name;
		std::string type;
		bool required = false;
	};

	struct TimelinePayloadSchemaInfo
	{
		std::uint64_t typeId = 0;
		std::string stableName;
		std::vector<TimelinePayloadFieldInfo> fields;
	};

	enum class TimelinePreviewState { Detached, Stopped, Playing, Paused, Completed, Error };

	struct TimelinePreviewStartRequest
	{
		std::string previewId;
		std::string canonicalJson;
		std::string sourceAssetPath;
		std::string ownerEntityGuid;
		bool safeEvents = false;
		bool includeSubTimelines = false;
	};

	struct TimelinePreviewPlaybackRequest
	{
		std::string previewId;
		double playRate = 1.0;
		int direction = 1;
		bool loopPlaybackRange = false;
		bool safeEvents = false;
		bool includeSubTimelines = true;
	};

	struct TimelinePreviewResult
	{
		bool success = false;
		TimelinePreviewState state = TimelinePreviewState::Detached;
		std::int64_t currentTick = 0;
		std::string message;
		std::string ownerEntityGuid;
	};

}
