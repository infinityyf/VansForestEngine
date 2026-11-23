#pragma once

#include "../../TimelineCore/VansTimelineAsset.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

namespace Vans
{
struct VansOpenAssetDocument;
class VansTimelineTrackExtensionRegistry;
class VansTimelinePropertyAccessRegistry;
namespace EditorAPI { class IEngineEditorAPI; }

struct TimelineEditResult
{
	bool success = false;
	std::string message;
	VansTimelineId objectId;
	bool conflict = false;
	std::string previewError;

	explicit operator bool() const { return success; }
};

class VansTimelineEditService
{
public:
	TimelineEditResult Open(const std::filesystem::path& sourcePath);
	TimelineEditResult Reload();
	bool NeedsReload() const;
	bool HasConflict() const;
	TimelineEditResult Save(EditorAPI::IEngineEditorAPI& editorAPI);
	TimelineEditResult RevertToSaved();
	TimelineEditResult Undo();
	TimelineEditResult Redo();

	TimelineEditResult BeginInteraction();
	TimelineEditResult CommitInteraction();
	TimelineEditResult CancelInteraction();
	bool IsInteracting() const { return m_InteractionSnapshot.has_value(); }

	TimelineEditResult AddBinding(VansTimelineBinding binding);
	TimelineEditResult AddGroup(VansTimelineGroup group);
	TimelineEditResult AddMarker(VansTimelineMarker marker);
	TimelineEditResult MoveMarker(VansTimelineId markerId, VansTimelineTick tick);
	TimelineEditResult AddTrack(VansTimelineTrackTypeId type, VansTimelineId bindingId,
		VansTimelineId groupId = {}, VansSerializedValue extensionData = VansSerializedValue::Object({}));
	std::vector<std::string_view> PropertyAccessorsForBinding(const VansTimelineBinding& binding) const;
	TimelineEditResult AddPropertyTrack(VansTimelineId bindingId, std::string_view accessorName);
	TimelineEditResult SetPropertyTrackAccessor(const VansTimelineId& trackId, std::string_view accessorName);
	TimelineEditResult SetExtensionData(const VansTimelineId& trackId, const VansTimelineId& sectionId,
		VansSerializedValue data);
	TimelineEditResult AddSection(VansTimelineId trackId, VansTimelineSection section);
	TimelineEditResult AddKey(VansTimelineId trackId, VansTimelineId sectionId,
		std::size_t channelIndex, VansTimelineKey key);
	TimelineEditResult MoveKey(VansTimelineId trackId, VansTimelineId sectionId,
		std::size_t channelIndex, VansTimelineId keyId, VansTimelineTick tick);
	TimelineEditResult MoveKeysBy(const std::unordered_set<VansTimelineId>& keyIds,
		VansTimelineTick deltaTicks);
	TimelineEditResult DuplicateKeys(const std::unordered_set<VansTimelineId>& keyIds,
		VansTimelineTick offsetTicks);
	TimelineEditResult SetKeyValue(VansTimelineId trackId, VansTimelineId sectionId,
		std::size_t channelIndex, VansTimelineId keyId, VansTimelineKeyValue value);
	TimelineEditResult ReplaceChannelKeys(VansTimelineId trackId, VansTimelineId sectionId,
		std::size_t channelIndex, std::vector<VansTimelineKey> keys);
	TimelineEditResult MoveSection(VansTimelineId trackId, VansTimelineId sectionId, VansTimelineTick startTick);
	TimelineEditResult MoveSectionsBy(const std::unordered_set<VansTimelineId>& sectionIds, VansTimelineTick deltaTicks);
	TimelineEditResult SlipSection(VansTimelineId trackId, VansTimelineId sectionId, VansTimelineTick sourceDeltaTicks);
	TimelineEditResult RippleMoveSection(VansTimelineId trackId, VansTimelineId sectionId, VansTimelineTick startTick);
	TimelineEditResult TrimSection(VansTimelineId trackId, VansTimelineId sectionId,
		VansTimelineTick startTick, VansTimelineTick durationTicks);
	TimelineEditResult RippleTrimSection(VansTimelineId trackId, VansTimelineId sectionId,
		VansTimelineTick startTick, VansTimelineTick durationTicks);
	TimelineEditResult ScaleSection(VansTimelineId trackId, VansTimelineId sectionId, VansTimelineTick durationTicks);
	TimelineEditResult LoopExtendSection(VansTimelineId trackId, VansTimelineId sectionId, VansTimelineTick durationTicks);
	bool CanRetimeSection(const VansTimelineTrack& track, const VansTimelineSection& section) const;
	TimelineEditResult SplitSection(VansTimelineId trackId, VansTimelineId sectionId, VansTimelineTick splitTick);
	bool CanSplitSection(const VansTimelineTrack& track, const VansTimelineSection& section, VansTimelineTick splitTick) const;
	TimelineEditResult DuplicateSection(VansTimelineId trackId, VansTimelineId sectionId, VansTimelineTick offsetTicks);
	TimelineEditResult PasteSection(VansTimelineId trackId, VansTimelineSection section, VansTimelineTick startTick);
	TimelineEditResult PasteTrack(VansTimelineTrack track);
	TimelineEditResult MoveTrack(VansTimelineId trackId, VansTimelineId groupId, VansTimelineId beforeTrackId = {});
	TimelineEditResult SetTrackLocked(VansTimelineId trackId, bool locked);
	TimelineEditResult SetPlaybackRange(VansTimelineTick startTick, VansTimelineTick endTick);
	TimelineEditResult RenameObject(const VansTimelineId& objectId, std::string name);
	TimelineEditResult RemoveObject(const VansTimelineId& objectId);
	TimelineEditResult ReplaceAsset(VansTimelineAsset asset);

	const VansTimelineAsset& Asset() const { return m_Asset; }
	const VansTimelineDiagnostics& Diagnostics() const { return m_Diagnostics; }
	const std::shared_ptr<VansOpenAssetDocument>& Document() const { return m_Document; }
	bool IsDirty() const;
	bool CanUndo() const;
	bool CanRedo() const;
	const VansTimelineTrackExtensionRegistry& TrackExtensions() const { return *m_TrackExtensions; }

	static VansTimelineId NewStableId();

private:
	VansSerializedValue DefaultExtensionData(VansTimelineTrackTypeId type) const;
	TimelineEditResult ValidateWorkingCopy();
	TimelineEditResult CommitWorkingCopy();
	TimelineEditResult FinishMutation(VansTimelineId objectId = {});
	VansTimelineTrack* FindTrack(const VansTimelineId& id);
	VansTimelineSection* FindSection(VansTimelineTrack& track, const VansTimelineId& id);
	const VansTimelineSection& SectionAtInteractionStart(
		const VansTimelineId& trackId, const VansTimelineSection& section) const;

	std::filesystem::path m_SourcePath;
	std::shared_ptr<VansOpenAssetDocument> m_Document;
	VansTimelineAsset m_Asset;
	VansTimelineDiagnostics m_Diagnostics;
	std::optional<VansTimelineAsset> m_InteractionSnapshot;
	std::uint64_t m_DocumentStateId = 0;
	std::uint64_t m_LastAttemptedStateId = 0;
	bool m_DraftConflict = false;
	const VansTimelineTrackExtensionRegistry* m_TrackExtensions = nullptr;
	const VansTimelinePropertyAccessRegistry* m_PropertyAccess = nullptr;
};
}
