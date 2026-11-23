#pragma once

#include "VansBaseWindowComponent.h"
#include "../Timeline/VansTimelineEditService.h"
#include "../Timeline/VansTimelinePreviewSession.h"
#include "../Timeline/VansTimelineTrackDescriptorRegistry.h"
#include "../../EngineAPILayer/Public/IPlayModeEditorAPI.h"
#include "../../EngineAPILayer/Public/TimelineDTOs.h"

#include <cstddef>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace VansGraphics
{
class VansTimelineEditorWindow final : public VansBaseWindowComponent
{
public:
	void Open(const std::string& timelinePath, std::string ownerEntityGuid = {});
	void Close();
	bool IsOpen() const { return m_IsOpen; }
	void ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI) override;

private:
	enum class SelectionKind { Asset, Binding, Track, Section, Channel, Key, Marker };
	struct Selection
	{
		SelectionKind kind = SelectionKind::Asset;
		Vans::VansTimelineId id;
		Vans::VansTimelineId trackId;
		Vans::VansTimelineId sectionId;
		std::size_t channelIndex = 0;
	};

	enum class TimelineRowKind { Track, Section, Channel };
	struct TimelineRow
	{
		TimelineRowKind kind = TimelineRowKind::Track;
		std::size_t trackIndex = 0;
		std::size_t sectionIndex = 0;
		std::size_t channelIndex = 0;
	};

	enum class CanvasDragKind { None, MoveSection, TrimSectionStart, TrimSectionEnd, MoveKey, MoveMarker };
	struct CanvasDrag
	{
		CanvasDragKind kind = CanvasDragKind::None;
		Vans::VansTimelineId trackId;
		Vans::VansTimelineId sectionId;
		Vans::VansTimelineId objectId;
		std::size_t channelIndex = 0;
		Vans::VansTimelineTick initialStartTick = 0;
		Vans::VansTimelineTick initialDurationTicks = 0;
		Vans::VansTimelineTick initialLocalTick = 0;
		float initialMouseX = 0.0f;
		Vans::VansTimelineTick initialKeyTick = 0;
	};

	void DrawToolbar();
	void DrawOutliner();
	void DrawTimeline();
	void SynchronizeVerticalScroll(std::optional<float>& appliedScroll);
	void DrawCurves();
	void DrawInspector();
	void DrawAddTrackMenu();
	void AddSelectedEntityBinding();
	void AddBindingForTarget(Vans::VansTimelineBinding binding);
	bool DrawBindingInspector(Vans::VansTimelineBinding& binding);
	bool DrawSectionCommands(const Vans::VansTimelineTrack& track, const Vans::VansTimelineSection& section);
	bool DrawAssetReference(const char* caption, const char* id, Vans::EditorAPI::AssetType type,
		std::string& guid, std::string& path);
	void AddSectionAtPlayhead(const Vans::VansTimelineId& trackId);
	void HandleShortcuts();
	void Save();
	void ApplyHistory(bool redo);
	void HandleCanvasDrag();
	bool EnsurePreview();
	void RefreshPreview();
	void ReloadWorkingCopy();
	bool ApplyEditResult(const Vans::TimelineEditResult& result);
	void SeekPreview(Vans::VansTimelineTick tick);
	void SetError(std::string message);
	void DeleteSelection();
	void CopySelection();
	void PasteSelection();
	void DuplicateSelection();
	void AddKeyAtPlayhead();
	void AddKey(const Vans::VansTimelineId& trackId, const Vans::VansTimelineId& sectionId,
		std::size_t channelIndex, Vans::VansTimelineTick globalTick);
	bool ApplyAsset(Vans::VansTimelineAsset asset);
	bool DrawSerializedValue(const char* label, Vans::VansSerializedValue& value, bool readOnly = false);
	bool DrawStructuredValue(const char* label, Vans::VansSerializedValue& value,
		const Vans::EditorAPI::TimelinePayloadSchemaInfo* schema = nullptr);
	bool DrawMarkerEvent(Vans::VansTimelineMarker& marker);
	bool DrawExtensionFields(const Vans::VansTimelineSourceSchema& schema,
		Vans::VansSerializedValue& data, const Vans::VansSerializedValue* inherited = nullptr);
	std::vector<TimelineRow> BuildRows() const;
	double TickToX(Vans::VansTimelineTick tick, double originX) const;
	Vans::VansTimelineTick XToTick(double x, double originX) const;
	Vans::VansTimelineTick SnapTick(Vans::VansTimelineTick tick) const;
	std::string FormatTick(Vans::VansTimelineTick tick) const;
	template<class Asset> auto* FindTrack(Asset& asset) const;
	template<class Asset> auto* FindSection(Asset& asset) const;
	template<class Asset> auto* FindChannel(Asset& asset) const;
	template<class Asset> auto* FindKey(Asset& asset) const;

	bool m_IsOpen = false;
	bool m_RevealWorkspace = false;
	std::string m_Path;
	std::string m_InstanceOwnerGuid;
	std::string m_LastError;
	std::string m_AssetReferenceSearch;
	std::string m_StructuredValueDraft;
	std::string m_StructuredValueError;
	Vans::EditorAPI::IEngineEditorAPI* m_ActiveAPI = nullptr;
	Vans::EditorAPI::IPlayModeEditorAPI* m_PlayModeAPI = nullptr;
	Vans::VansTimelineEditService m_Edit;
	std::vector<Vans::VansTimelineTrackDescriptor> m_TrackDescriptors;
	Vans::VansTimelinePreviewSession m_Preview;
	Selection m_Selection;
	CanvasDrag m_CanvasDrag;
	Vans::VansTimelineTick m_Playhead = 0;
	Vans::VansTimelineTick m_ViewStart = 0;
	double m_PixelsPerTick = 0.01;
	float m_RowHeight = 27.0f;
	float m_VerticalScroll = 0.0f;
	std::optional<float> m_OutlinerAppliedScroll;
	std::optional<float> m_CanvasAppliedScroll;
	float m_LastCanvasWidth = 640.0f;
	bool m_SnapEnabled = true;
	bool m_PreviewSafeEvents = false;
	bool m_IncludeSubTimelines = true;
	std::unordered_set<Vans::VansTimelineId> m_CollapsedTracks;
	std::optional<Vans::VansTimelineTrack> m_TrackClipboard;
	std::optional<Vans::VansTimelineSection> m_SectionClipboard;
};
}
