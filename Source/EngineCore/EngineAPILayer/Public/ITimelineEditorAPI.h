#pragma once

#include "TimelineDTOs.h"

#include <cstdint>
#include <string>

namespace Vans { struct VansSerializedValue; }

namespace Vans::EditorAPI
{
	class ITimelineEditorAPI
	{
	public:
		virtual ~ITimelineEditorAPI() = default;
		virtual std::vector<TimelinePayloadSchemaInfo> GetTimelinePayloadSchemas() const = 0;
		virtual bool ValidateTimelinePayload(std::uint64_t typeId,
			const VansSerializedValue& payload, std::string& error) const = 0;
		virtual TimelinePreviewResult StartTimelinePreview(
			const TimelinePreviewStartRequest& request) = 0;
		virtual TimelinePreviewResult ConfigureTimelinePreviewPlayback(
			const TimelinePreviewPlaybackRequest& request) = 0;
		virtual TimelinePreviewResult PlayTimelinePreview(const std::string& previewId) = 0;
		virtual TimelinePreviewResult PauseTimelinePreview(const std::string& previewId) = 0;
		virtual TimelinePreviewResult SeekTimelinePreview(
			const std::string& previewId, std::int64_t tick, bool safeEdges) = 0;
		virtual TimelinePreviewResult StopTimelinePreview(const std::string& previewId) = 0;
		virtual TimelinePreviewResult GetTimelinePreview(const std::string& previewId) const = 0;
	};
}
