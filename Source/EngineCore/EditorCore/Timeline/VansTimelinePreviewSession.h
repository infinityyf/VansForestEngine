#pragma once

#include "../../TimelineCore/VansTimelineAsset.h"

#include <cstdint>
#include <string>

namespace Vans::EditorAPI { class ITimelineEditorAPI; }

namespace Vans
{
enum class VansTimelinePreviewState
{
	Detached,
	Ready,
	Playing,
	Paused,
	Scrubbing,
	Restoring,
	Faulted
};

class VansTimelinePreviewSession
{
public:
	~VansTimelinePreviewSession();

	bool Attach(EditorAPI::ITimelineEditorAPI& editorAPI, const VansTimelineAsset& asset,
		std::string sourceAssetPath, std::string ownerEntityGuid,
		bool safeEvents, bool includeSubTimelines,
		int playbackDirection, bool loopPlaybackRange, std::string& error);
	bool Refresh(const VansTimelineAsset& asset, std::string& error);
	bool SetOptions(bool safeEvents, bool includeSubTimelines, std::string& error);
	bool Play(VansTimelineTick tick, std::string& error);
	bool Pause(std::string& error);
	bool Seek(VansTimelineTick tick, std::string& error, bool allowSafeEdges = true);
	void RestoreAndDetach();
	bool Poll();

	VansTimelinePreviewState State() const { return m_State; }
	VansTimelineTick CurrentTick() const { return m_CurrentTick; }

private:
	bool ConfigurePlayback(std::string& error);
	bool Start(const VansTimelineAsset& asset, std::string& error);
	static std::string MakeSessionId();

	EditorAPI::ITimelineEditorAPI* m_EditorAPI = nullptr;
	std::string m_SessionId;
	std::string m_SourceAssetPath;
	std::string m_OwnerEntityGuid;
	VansTimelinePreviewState m_State = VansTimelinePreviewState::Detached;
	VansTimelineTick m_CurrentTick = 0;
	bool m_SafeEvents = false;
	bool m_IncludeSubTimelines = false;
	int m_PlaybackDirection = 1;
	bool m_LoopPlaybackRange = false;
};
}
