#include "VansTimelineEditService.h"

#include "../../AssetCore/VansAssetGuid.h"
#include "../../SceneCore/VansComponentTypeCatalog.h"
#include "../../SceneRuntime/VansRuntimeComponentTypes.h"
#include "../../TimelineCore/VansTimelineSerialization.h"
#include "../../TimelineCore/VansTimelineTrackExtensionRegistry.h"
#include "../../TimelineCore/VansTimelineValidator.h"
#include "../../Timeline/VansEngineTimelineRegistry.h"
#include "../../TimelineRuntime/VansTimelinePropertyAccessRegistry.h"
#include "../../AuthoringCore/VansAssetDocumentEditService.h"
#include "../../AuthoringCore/VansAssetDocumentRegistry.h"
#include "../VansEditorAssetSaveService.h"
#include "../VansEditorPropertyDescriptorRegistry.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>

namespace Vans
{
namespace
{
TimelineEditResult Failure(std::string message, bool conflict = false)
{
	return { false, std::move(message), {}, conflict };
}

bool IsLockedObject(const VansTimelineAsset& asset, const VansTimelineId& id)
{
	for (const auto& track : asset.tracks)
	{
		if (track.id == id) return track.locked;
		for (const auto& section : track.sections)
		{
			const bool locked = track.locked || section.locked;
			if (section.id == id) return locked;
			for (const auto& channel : section.channels)
			{
				if (channel.id == id) return locked;
				for (const auto& key : channel.keys) if (key.id == id) return locked;
			}
		}
	}
	return false;
}

std::string ShiftFollowingSections(VansTimelineTrack& track, const VansTimelineId& editedId,
	VansTimelineTick fromTick, VansTimelineTick delta, VansTimelineTick timelineDuration)
{
	if (delta == 0) return {};
	for (const auto& section : track.sections)
	{
		if (section.id == editedId || section.startTick < fromTick) continue;
		if (section.locked) return "Ripple edit would move a locked section";
		if (delta < -section.startTick || delta > timelineDuration - section.durationTicks - section.startTick)
			return "Ripple edit would place a section outside the Timeline duration";
	}
	for (auto& section : track.sections)
		if (section.id != editedId && section.startTick >= fromTick) section.startTick += delta;
	return {};
}

std::optional<double> ShiftedSourceOffset(const VansTimelineSection& section, VansTimelineTick delta)
{
	const auto advance = static_cast<long double>(delta) * section.playRate;
	const auto offset = VansTimelineSectionTimeMapper::SnapTickBoundary(
		static_cast<long double>(section.sourceOffsetTicks) + advance,
		std::abs(static_cast<long double>(section.sourceOffsetTicks)) + std::abs(advance));
	if (!std::isfinite(offset) || offset < 0 ||
		offset >= static_cast<long double>(std::numeric_limits<VansTimelineTick>::max())) return std::nullopt;
	return static_cast<double>(offset);
}

std::optional<VansTimelineTick> RetimeSourceEnd(const VansTimelineSection& section)
{
	if (section.durationTicks <= 0 || section.sourceInTick < 0 ||
		section.playRate <= 0.0 || !std::isfinite(section.playRate) ||
		!std::isfinite(section.sourceOffsetTicks) || section.sourceOffsetTicks < 0.0) return std::nullopt;
	if (section.sourceOutTick > section.sourceInTick) return section.sourceOutTick;
	if (section.durationTicks > std::numeric_limits<VansTimelineTick>::max() - section.sourceInTick)
		return std::nullopt;
	return section.sourceInTick + section.durationTicks;
}

bool MatchesPropertyBinding(const VansTimelineBinding& binding, std::uint16_t componentType)
{
	if (binding.kind == VansTimelineBindingKind::SceneEntity) return true;
	return (binding.kind == VansTimelineBindingKind::SceneComponent ||
		binding.kind == VansTimelineBindingKind::UIComponent) &&
		VansComponentTypeCatalog::RuntimeTypeId(binding.componentType) == componentType;
}

std::optional<VansSerializedValue> PropertyTrackData(const VansTimelinePropertyAccessDescriptor& accessor)
{
	const auto& components = VansComponentTypeCatalog::All();
	const auto component = std::find_if(components.begin(), components.end(),
		[&](const auto& entry) { return entry.runtimeTypeId == accessor.componentTypeId; });
	if (component == components.end()) return std::nullopt;
	return VansSerializedValue::Object({
		{ "descriptorId", VansSerializedValue::String(accessor.stableName) },
		{ "componentType", VansSerializedValue::String(std::string(component->runtimeKey)) },
		{ "valueType", VansSerializedValue::String(VansTimelineSerialization::ValueTypeName(accessor.valueType)) }
	});
}

void RegenerateSectionIds(VansTimelineSection& section)
{
	section.id = VansTimelineEditService::NewStableId();
	for (VansTimelineChannel& channel : section.channels)
	{
		channel.id = VansTimelineEditService::NewStableId();
		for (VansTimelineKey& key : channel.keys)
			key.id = VansTimelineEditService::NewStableId();
	}
	for (VansTimelineRange& range : section.ranges)
		range.id = VansTimelineEditService::NewStableId();
}

}

VansTimelineId VansTimelineEditService::NewStableId()
{
	return VansAssetGuid::New().ToString();
}

VansSerializedValue VansTimelineEditService::DefaultExtensionData(VansTimelineTrackTypeId type) const
{
	const VansTimelineTrackExtensionDescriptor* descriptor =
		m_TrackExtensions ? m_TrackExtensions->Resolve(type) : nullptr;
	if (!descriptor) return VansSerializedValue::Object({});
	std::vector<std::pair<std::string, VansSerializedValue>> fields;
	fields.reserve(descriptor->sourceSchema.fields.size());
	for (const VansTimelineSourceField& field : descriptor->sourceSchema.fields)
		fields.emplace_back(field.name, VansTimelineEncodeSourceValue(field.defaultValue));
	return VansSerializedValue::Object(std::move(fields));
}

TimelineEditResult VansTimelineEditService::Open(const std::filesystem::path& sourcePath)
{
	const VansEngineTimelineCatalog catalog = VansGetEngineTimelineCatalog();
	if (!catalog) return Failure(std::string(catalog.error));
	m_TrackExtensions = catalog.trackExtensions;
	m_PropertyAccess = catalog.propertyAccess;
	m_SourcePath = sourcePath;
	m_Document = VansAssetDocumentRegistry::Get().GetOrOpen(sourcePath);
	if (!m_Document || !m_Document->sourceDocument.IsLoaded())
		return Failure(m_Document ? m_Document->lastError : "Timeline document could not be opened");
	return Reload();
}

TimelineEditResult VansTimelineEditService::Reload()
{
	const auto current = VansAssetDocumentRegistry::Get().Find(m_SourcePath);
	if (!current || !current->sourceDocument.IsLoaded())
		return Failure("Timeline document is not open");
	std::string error;
	VansTimelineAsset decoded;
	const auto state = current->sourceDocument.CurrentStateId();
	m_LastAttemptedStateId = state;
	if (!VansTimelineSerialization::DecodeSerialized(
		current->sourceDocument.SerializedRootSnapshot(), decoded, error))
		return Failure(std::move(error));
	m_Document = current;
	m_Asset = std::move(decoded);
	m_DocumentStateId = state;
	m_InteractionSnapshot.reset();
	m_DraftConflict = false;
	return ValidateWorkingCopy();
}

bool VansTimelineEditService::NeedsReload() const
{
	return m_Document && m_LastAttemptedStateId != m_Document->sourceDocument.CurrentStateId();
}

bool VansTimelineEditService::HasConflict() const
{
	return m_DraftConflict || (IsInteracting() && m_Document &&
		m_DocumentStateId != m_Document->sourceDocument.CurrentStateId());
}

TimelineEditResult VansTimelineEditService::ValidateWorkingCopy()
{
	VansTimelineValidationContext context;
	context.extensions = m_TrackExtensions;
	context.requireRuntimeCapabilities = false;
	m_Diagnostics = VansTimelineValidator::Validate(m_Asset, context);
	if (VansTimelineValidator::HasErrors(m_Diagnostics))
	{
		const auto found = std::find_if(m_Diagnostics.begin(), m_Diagnostics.end(), [](const auto& item)
		{
			return item.severity == VansTimelineDiagnosticSeverity::Error;
		});
		return Failure(found == m_Diagnostics.end() ? "Timeline validation failed" : found->message);
	}
	return { true, {}, {} };
}

TimelineEditResult VansTimelineEditService::CommitWorkingCopy()
{
	if (!m_Document) return Failure("Timeline document is not open");
	if (HasConflict() || m_DocumentStateId != m_Document->sourceDocument.CurrentStateId())
		return Failure("Timeline document changed since this draft was loaded", true);
	VansTimelineSerialization::Normalize(m_Asset);
	if (TimelineEditResult validation = ValidateWorkingCopy(); !validation)
		return validation;
	const AssetDocumentEditResult result = VansAssetDocumentEditService::ReplaceRoot(
		m_Document->sourceDocument, VansTimelineSerialization::EncodeSerialized(m_Asset), m_DocumentStateId);
	if (!result && result.message != "Asset property is unchanged")
		return Failure(result.message, result.conflict);
	m_DocumentStateId = m_Document->sourceDocument.CurrentStateId();
	m_LastAttemptedStateId = m_DocumentStateId;
	return { true, {}, {}, false, result.previewError };
}

TimelineEditResult VansTimelineEditService::FinishMutation(VansTimelineId objectId)
{
	if (IsInteracting())
	{
		TimelineEditResult validation = ValidateWorkingCopy();
		validation.objectId = std::move(objectId);
		return validation;
	}
	TimelineEditResult result = CommitWorkingCopy();
	result.objectId = std::move(objectId);
	if (result.conflict)
		m_DraftConflict = true;
	else if (!result)
		Reload();
	return result;
}

TimelineEditResult VansTimelineEditService::SetPlaybackRange(
	VansTimelineTick startTick,
	VansTimelineTick endTick)
{
	if (startTick < 0 || endTick <= startTick || endTick > m_Asset.durationTicks)
		return Failure("Playback range must be non-empty and contained by the Timeline duration");
	m_Asset.playbackRange = { startTick, endTick };
	return FinishMutation();
}

TimelineEditResult VansTimelineEditService::RenameObject(
	const VansTimelineId& objectId,
	std::string name)
{
	if (IsLockedObject(m_Asset, objectId)) return Failure("Timeline object is locked");
	if (name.empty()) return Failure("Timeline names cannot be empty");
	if (objectId.empty())
	{
		m_Asset.metadata.displayName = std::move(name);
		return FinishMutation();
	}
	for (auto& binding : m_Asset.bindings)
		if (binding.id == objectId) { binding.displayName = std::move(name); return FinishMutation(objectId); }
	for (auto& group : m_Asset.groups)
		if (group.id == objectId) { group.name = std::move(name); return FinishMutation(objectId); }
	for (auto& track : m_Asset.tracks)
	{
		if (track.id == objectId) { track.name = std::move(name); return FinishMutation(objectId); }
		for (auto& section : track.sections)
		{
			if (section.id == objectId) { section.name = std::move(name); return FinishMutation(objectId); }
			for (auto& channel : section.channels)
				if (channel.id == objectId) { channel.name = std::move(name); return FinishMutation(objectId); }
		}
	}
	for (auto& marker : m_Asset.markers)
		if (marker.id == objectId) { marker.label = std::move(name); return FinishMutation(objectId); }
	return Failure("Timeline object does not support renaming or no longer exists");
}

TimelineEditResult VansTimelineEditService::Save(EditorAPI::IEngineEditorAPI& editorAPI)
{
	if (HasConflict()) return Failure("Reload the latest Timeline before saving", true);
	TimelineEditResult edit{ true, {}, {} };
	if (IsInteracting())
	{
		edit = CommitInteraction();
		if (!edit) return edit;
	}
	if (!m_Document) return Failure("Timeline document is not open");
	const VansAssetSaveResult result = VansEditorAssetSaveService::Get().SaveAsset(editorAPI, m_Document);
	if (!result) return Failure(result.message.empty() ? "Timeline save failed" : result.message);
	if (!result.previewError.empty()) edit.previewError = result.previewError;
	return edit;
}

TimelineEditResult VansTimelineEditService::RevertToSaved()
{
	if (!m_Document) return Failure("Timeline document is not open");
	if (HasConflict()) return Failure("Reload the latest Timeline before changing its history", true);
	if (IsInteracting()) CancelInteraction();
	const AssetDocumentEditResult result = VansAssetDocumentEditService::RevertToSaved(m_Document->sourceDocument);
	if (!result) return Failure(result.message);
	auto reloaded = Reload();
	reloaded.previewError = result.previewError;
	return reloaded;
}

TimelineEditResult VansTimelineEditService::Undo()
{
	if (!m_Document) return Failure("Timeline document is not open");
	if (HasConflict()) return Failure("Reload the latest Timeline before changing its history", true);
	if (IsInteracting()) CancelInteraction();
	const AssetDocumentEditResult result = VansAssetDocumentEditService::Undo(m_Document->sourceDocument);
	if (!result) return Failure(result.message);
	auto reloaded = Reload();
	reloaded.previewError = result.previewError;
	return reloaded;
}

TimelineEditResult VansTimelineEditService::Redo()
{
	if (!m_Document) return Failure("Timeline document is not open");
	if (HasConflict()) return Failure("Reload the latest Timeline before changing its history", true);
	if (IsInteracting()) CancelInteraction();
	const AssetDocumentEditResult result = VansAssetDocumentEditService::Redo(m_Document->sourceDocument);
	if (!result) return Failure(result.message);
	auto reloaded = Reload();
	reloaded.previewError = result.previewError;
	return reloaded;
}

TimelineEditResult VansTimelineEditService::BeginInteraction()
{
	if (!m_Document) return Failure("Timeline document is not open");
	if (HasConflict() || m_DocumentStateId != m_Document->sourceDocument.CurrentStateId())
		return Failure("Reload the latest Timeline before editing", true);
	if (IsInteracting()) return Failure("A Timeline interaction is already active");
	m_InteractionSnapshot = m_Asset;
	return { true, {}, {} };
}

TimelineEditResult VansTimelineEditService::CommitInteraction()
{
	if (!IsInteracting()) return Failure("No Timeline interaction is active");
	TimelineEditResult result = CommitWorkingCopy();
	if (result) m_InteractionSnapshot.reset();
	else if (result.conflict) m_DraftConflict = true;
	return result;
}

TimelineEditResult VansTimelineEditService::CancelInteraction()
{
	if (!IsInteracting()) return Failure("No Timeline interaction is active");
	if (HasConflict()) return Reload();
	m_Asset = std::move(*m_InteractionSnapshot);
	m_InteractionSnapshot.reset();
	return ValidateWorkingCopy();
}

TimelineEditResult VansTimelineEditService::AddBinding(VansTimelineBinding binding)
{
	if (binding.id.empty()) binding.id = NewStableId();
	const VansTimelineId id = binding.id;
	if (binding.displayName.empty()) binding.displayName = "Binding";
	m_Asset.bindings.push_back(std::move(binding));
	return FinishMutation(id);
}

TimelineEditResult VansTimelineEditService::AddGroup(VansTimelineGroup group)
{
	if (group.id.empty()) group.id = NewStableId();
	const VansTimelineId id = group.id;
	if (group.name.empty()) group.name = "Folder";
	group.order = static_cast<std::int32_t>(m_Asset.groups.size());
	m_Asset.groups.push_back(std::move(group));
	return FinishMutation(id);
}

TimelineEditResult VansTimelineEditService::AddMarker(VansTimelineMarker marker)
{
	if (marker.id.empty()) marker.id = NewStableId();
	const VansTimelineId id = marker.id;
	if (marker.label.empty()) marker.label = "Marker";
	marker.tick = std::clamp(marker.tick, VansTimelineTick{ 0 }, m_Asset.durationTicks);
	m_Asset.markers.push_back(std::move(marker));
	return FinishMutation(id);
}

TimelineEditResult VansTimelineEditService::MoveMarker(VansTimelineId markerId, VansTimelineTick tick)
{
	const auto marker = std::find_if(m_Asset.markers.begin(), m_Asset.markers.end(),
		[&](const auto& value) { return value.id == markerId; });
	if (marker == m_Asset.markers.end()) return Failure("Timeline marker does not exist");
	marker->tick = std::clamp(tick, VansTimelineTick{ 0 }, m_Asset.durationTicks);
	return FinishMutation(std::move(markerId));
}

TimelineEditResult VansTimelineEditService::AddTrack(
	VansTimelineTrackTypeId type,
	VansTimelineId bindingId,
	VansTimelineId groupId,
	VansSerializedValue extensionData)
{
	const VansTimelineTrackExtensionDescriptor* descriptor =
		m_TrackExtensions ? m_TrackExtensions->Resolve(type) : nullptr;
	if (!descriptor) return Failure("Timeline track extension is not registered");
	VansTimelineTrack track;
	track.id = NewStableId();
	track.type = VansTimelineTrackTypeRef::FromName(descriptor->stableName);
	track.name = descriptor->displayName;
	track.bindingId = std::move(bindingId);
	track.groupId = std::move(groupId);
	track.order = static_cast<std::int32_t>(m_Asset.tracks.size());
	track.extensionData = extensionData.kind == VansSerializedValue::Kind::Object && extensionData.objectFields.empty()
		? DefaultExtensionData(type) : std::move(extensionData);
	const VansTimelineId id = track.id;
	m_Asset.tracks.push_back(std::move(track));
	return FinishMutation(id);
}

std::vector<std::string_view> VansTimelineEditService::PropertyAccessorsForBinding(
	const VansTimelineBinding& binding) const
{
	std::vector<std::string_view> result;
	if (m_PropertyAccess)
		for (const auto& accessor : m_PropertyAccess->Descriptors())
			if (MatchesPropertyBinding(binding, accessor.componentTypeId)) result.push_back(accessor.stableName);
	return result;
}

TimelineEditResult VansTimelineEditService::AddPropertyTrack(VansTimelineId bindingId, std::string_view accessorName)
{
	const auto* accessor = m_PropertyAccess ? m_PropertyAccess->Resolve(accessorName) : nullptr;
	const auto binding = std::find_if(m_Asset.bindings.begin(), m_Asset.bindings.end(),
		[&](const auto& item) { return item.id == bindingId; });
	if (!accessor || binding == m_Asset.bindings.end() || !MatchesPropertyBinding(*binding, accessor->componentTypeId))
		return Failure("Timeline property requires a compatible scene or component binding");
	auto data = PropertyTrackData(*accessor);
	if (!data) return Failure("Timeline property component is not registered");
	return AddTrack(VansMakeStableId<VansTimelineTrackTypeTag>(TimelineNames::Property),
		std::move(bindingId), {}, std::move(*data));
}

TimelineEditResult VansTimelineEditService::SetPropertyTrackAccessor(
	const VansTimelineId& trackId, std::string_view accessorName)
{
	auto* track = FindTrack(trackId);
	const auto* accessor = m_PropertyAccess ? m_PropertyAccess->Resolve(accessorName) : nullptr;
	if (!track || track->type.stableName != TimelineNames::Property || track->locked || !accessor)
		return Failure("Timeline property requires an unlocked property track and a registered accessor");
	const auto binding = std::find_if(m_Asset.bindings.begin(), m_Asset.bindings.end(),
		[&](const auto& item) { return item.id == track->bindingId; });
	if (binding == m_Asset.bindings.end() || !MatchesPropertyBinding(*binding, accessor->componentTypeId))
		return Failure("Timeline property requires a compatible scene or component binding");
	auto data = PropertyTrackData(*accessor);
	if (!data) return Failure("Timeline property component is not registered");
	return SetExtensionData(trackId, {}, std::move(*data));
}

TimelineEditResult VansTimelineEditService::SetExtensionData(
	const VansTimelineId& trackId, const VansTimelineId& sectionId, VansSerializedValue data)
{
	auto* track = FindTrack(trackId);
	if (!track || track->locked) return Failure("Timeline track is missing or locked");
	const auto* descriptor = m_TrackExtensions ? m_TrackExtensions->Resolve(track->type.typeId) : nullptr;
	if (!descriptor || data.kind != VansSerializedValue::Kind::Object)
		return Failure("Timeline track requires registered extension fields");

	auto next = *track;
	if (sectionId.empty())
		next.extensionData = std::move(data);
	else
	{
		auto* section = FindSection(next, sectionId);
		if (!section || section->locked) return Failure("Timeline section is missing or locked");
		if (track->type.stableName == TimelineNames::Property)
			return Failure("Timeline property fields belong to the track");
		if (data.objectFields.empty()) section->extensionData.reset();
		else section->extensionData = std::move(data);
	}
	for (auto& section : next.sections)
	{
		if (!sectionId.empty() && section.id != sectionId) continue;
		const auto effective = section.extensionData
			? VansMergeTimelineExtensionData(next.extensionData, *section.extensionData) : next.extensionData;
		for (const auto& schema : descriptor->sourceSchema.channels)
		{
			if (schema.typeField.empty()) continue;
			const auto channel = std::find_if(section.channels.begin(), section.channels.end(),
				[&](const auto& entry) { return entry.name == schema.name; });
			if (channel == section.channels.end()) continue;
			const auto type = VansTimelineResolveChannelType(schema, effective);
			if (channel->type == type) continue;
			if (section.locked || !channel->keys.empty())
				return Failure("Timeline cannot change the value type of a locked section or keyed channel");
			channel->type = type;
		}
	}

	std::swap(*track, next);
	auto result = FinishMutation(sectionId.empty() ? trackId : sectionId);
	if (!result && IsInteracting())
	{
		std::swap(*track, next);
		ValidateWorkingCopy();
	}
	return result;
}

VansTimelineTrack* VansTimelineEditService::FindTrack(const VansTimelineId& id)
{
	const auto found = std::find_if(m_Asset.tracks.begin(), m_Asset.tracks.end(),
		[&](const auto& item) { return item.id == id; });
	return found == m_Asset.tracks.end() ? nullptr : &*found;
}

VansTimelineSection* VansTimelineEditService::FindSection(VansTimelineTrack& track, const VansTimelineId& id)
{
	const auto found = std::find_if(track.sections.begin(), track.sections.end(),
		[&](const auto& item) { return item.id == id; });
	return found == track.sections.end() ? nullptr : &*found;
}

TimelineEditResult VansTimelineEditService::AddSection(VansTimelineId trackId, VansTimelineSection section)
{
	VansTimelineTrack* track = FindTrack(trackId);
	if (!track) return Failure("Timeline track does not exist");
	if (track->locked) return Failure("Timeline track is locked");
	if (section.id.empty()) section.id = NewStableId();
	if (section.name.empty()) section.name = track->name;
	if (section.durationTicks <= 0) section.durationTicks = std::max<VansTimelineTick>(1, m_Asset.durationTicks / 10);
	if (section.channels.empty())
	{
		const VansTimelineTrackExtensionDescriptor* descriptor =
			m_TrackExtensions ? m_TrackExtensions->Resolve(track->type.typeId) : nullptr;
		if (!descriptor) return Failure("Timeline track extension is not registered");
		const auto effective = section.extensionData
			? VansMergeTimelineExtensionData(track->extensionData, *section.extensionData) : track->extensionData;
		for (const VansTimelineChannelSchema& expected : descriptor->sourceSchema.channels)
		{
			VansTimelineChannel channel;
			channel.id = NewStableId();
			channel.name = expected.name;
			channel.type = VansTimelineResolveChannelType(expected, effective);
			section.channels.push_back(std::move(channel));
		}
	}
	const VansTimelineId id = section.id;
	track->sections.push_back(std::move(section));
	return FinishMutation(id);
}

TimelineEditResult VansTimelineEditService::AddKey(
	VansTimelineId trackId,
	VansTimelineId sectionId,
	std::size_t channelIndex,
	VansTimelineKey key)
{
	VansTimelineTrack* track = FindTrack(trackId);
	VansTimelineSection* section = track ? FindSection(*track, sectionId) : nullptr;
	if (!section || channelIndex >= section->channels.size()) return Failure("Timeline channel does not exist");
	if (track->locked || section->locked) return Failure("Timeline section is locked");
	if (key.id.empty()) key.id = NewStableId();
	const VansTimelineId id = key.id;
	section->channels[channelIndex].keys.push_back(std::move(key));
	return FinishMutation(id);
}

TimelineEditResult VansTimelineEditService::MoveKey(
	VansTimelineId trackId,
	VansTimelineId sectionId,
	std::size_t channelIndex,
	VansTimelineId keyId,
	VansTimelineTick tick)
{
	VansTimelineTrack* track = FindTrack(trackId);
	VansTimelineSection* section = track ? FindSection(*track, sectionId) : nullptr;
	if (!section || channelIndex >= section->channels.size()) return Failure("Timeline channel does not exist");
	if (track->locked || section->locked) return Failure("Timeline section is locked");
	auto& keys = section->channels[channelIndex].keys;
	const auto key = std::find_if(keys.begin(), keys.end(), [&](const auto& item) { return item.id == keyId; });
	if (key == keys.end()) return Failure("Timeline key does not exist");
	key->tick = std::clamp(tick, VansTimelineTick{ 0 }, std::max<VansTimelineTick>(0, section->KeyEndTick() - 1));
	return FinishMutation(std::move(keyId));
}

TimelineEditResult VansTimelineEditService::MoveKeysBy(
	const std::unordered_set<VansTimelineId>& keyIds,
	VansTimelineTick deltaTicks)
{
	if (keyIds.empty()) return Failure("Timeline key selection is empty");
	VansTimelineTick minimumDelta = std::numeric_limits<VansTimelineTick>::min();
	VansTimelineTick maximumDelta = std::numeric_limits<VansTimelineTick>::max();
	bool found = false;
	for (const auto& track : m_Asset.tracks)
		for (const auto& section : track.sections)
		{
			const auto keyEnd = section.KeyEndTick();
			for (const auto& channel : section.channels)
				for (const auto& key : channel.keys)
					if (keyIds.find(key.id) != keyIds.end())
					{
						if (track.locked || section.locked) return Failure("Timeline selected keys include a locked section");
						minimumDelta = std::max(minimumDelta, -key.tick);
						maximumDelta = std::min(maximumDelta,
							std::max<VansTimelineTick>(0, keyEnd - 1) - key.tick);
						found = true;
					}
		}
	if (!found) return Failure("Timeline key selection no longer exists");
	deltaTicks = std::clamp(deltaTicks, minimumDelta, maximumDelta);
	for (auto& track : m_Asset.tracks)
		for (auto& section : track.sections)
			for (auto& channel : section.channels)
				for (auto& key : channel.keys)
					if (keyIds.find(key.id) != keyIds.end()) key.tick += deltaTicks;
	return FinishMutation(*keyIds.begin());
}

TimelineEditResult VansTimelineEditService::DuplicateKeys(
	const std::unordered_set<VansTimelineId>& keyIds,
	VansTimelineTick offsetTicks)
{
	if (keyIds.empty() || offsetTicks == 0) return Failure("Timeline key duplication requires a non-zero offset");
	const VansTimelineAsset original = m_Asset;
	VansTimelineId lastId;
	bool found = false;
	for (auto& track : m_Asset.tracks)
		for (auto& section : track.sections)
		{
			const auto keyEnd = section.KeyEndTick();
			for (auto& channel : section.channels)
			{
				std::vector<VansTimelineKey> copies;
				for (const auto& key : channel.keys)
				{
					if (keyIds.find(key.id) == keyIds.end()) continue;
					if (track.locked || section.locked)
					{
						m_Asset = original;
						return Failure("Timeline selected keys include a locked section");
					}
					VansTimelineKey copy = key;
					copy.id = NewStableId();
					if (offsetTicks < -key.tick || offsetTicks >= keyEnd - key.tick)
					{
						m_Asset = original;
						return Failure("Duplicated Timeline keys would leave their section range");
					}
					copy.tick += offsetTicks;
					const bool collision = std::any_of(channel.keys.begin(), channel.keys.end(), [&](const auto& item)
					{
						return item.tick == copy.tick;
					}) || std::any_of(copies.begin(), copies.end(), [&](const auto& item)
					{
						return item.tick == copy.tick;
					});
					if (collision)
					{
						m_Asset = original;
						return Failure("Duplicated Timeline keys would collide at the same tick");
					}
					lastId = copy.id;
					copies.push_back(std::move(copy));
					found = true;
				}
				channel.keys.insert(channel.keys.end(),
					std::make_move_iterator(copies.begin()), std::make_move_iterator(copies.end()));
				std::stable_sort(channel.keys.begin(), channel.keys.end(), [](const auto& left, const auto& right)
				{
					return left.tick < right.tick;
				});
			}
		}
	if (!found) return Failure("Timeline key selection no longer exists");
	return FinishMutation(lastId);
}

TimelineEditResult VansTimelineEditService::SetKeyValue(
	VansTimelineId trackId,
	VansTimelineId sectionId,
	std::size_t channelIndex,
	VansTimelineId keyId,
	VansTimelineKeyValue value)
{
	VansTimelineTrack* track = FindTrack(trackId);
	VansTimelineSection* section = track ? FindSection(*track, sectionId) : nullptr;
	if (!section || channelIndex >= section->channels.size()) return Failure("Timeline channel does not exist");
	if (track->locked || section->locked) return Failure("Timeline section is locked");
	auto& keys = section->channels[channelIndex].keys;
	const auto key = std::find_if(keys.begin(), keys.end(), [&](const auto& item) { return item.id == keyId; });
	if (key == keys.end()) return Failure("Timeline key does not exist");
	key->value = std::move(value);
	return FinishMutation(std::move(keyId));
}

TimelineEditResult VansTimelineEditService::ReplaceChannelKeys(
	VansTimelineId trackId,
	VansTimelineId sectionId,
	std::size_t channelIndex,
	std::vector<VansTimelineKey> keys)
{
	VansTimelineTrack* track = FindTrack(trackId);
	VansTimelineSection* section = track ? FindSection(*track, sectionId) : nullptr;
	if (!section || channelIndex >= section->channels.size())
		return Failure("Timeline channel does not exist");
	if (track->locked || section->locked) return Failure("Timeline section is locked");
	section->channels[channelIndex].keys = std::move(keys);
	return FinishMutation(section->channels[channelIndex].id);
}

TimelineEditResult VansTimelineEditService::MoveSection(
	VansTimelineId trackId,
	VansTimelineId sectionId,
	VansTimelineTick startTick)
{
	VansTimelineTrack* track = FindTrack(trackId);
	VansTimelineSection* section = track ? FindSection(*track, sectionId) : nullptr;
	if (!section) return Failure("Timeline section does not exist");
	if (track->locked || section->locked) return Failure("Timeline section is locked");
	section->startTick = std::clamp(startTick, VansTimelineTick{ 0 }, m_Asset.durationTicks - section->durationTicks);
	return FinishMutation(sectionId);
}

TimelineEditResult VansTimelineEditService::MoveSectionsBy(
	const std::unordered_set<VansTimelineId>& sectionIds,
	VansTimelineTick deltaTicks)
{
	if (sectionIds.empty()) return Failure("Timeline multi-section move has no selection");
	std::vector<VansTimelineSection*> sections;
	for (VansTimelineTrack& track : m_Asset.tracks)
		for (VansTimelineSection& section : track.sections)
			if (sectionIds.find(section.id) != sectionIds.end())
			{
				if (track.locked || section.locked) return Failure("Timeline selected sections include a locked object");
				sections.push_back(&section);
			}
	if (sections.empty()) return Failure("Timeline multi-section selection does not exist");
	for (const VansTimelineSection* section : sections)
		if (deltaTicks < -section->startTick ||
			deltaTicks > m_Asset.durationTicks - section->durationTicks - section->startTick)
			return Failure("Multi-section move would leave the Timeline duration");
	for (VansTimelineSection* section : sections) section->startTick += deltaTicks;
	return FinishMutation();
}

TimelineEditResult VansTimelineEditService::SlipSection(
	VansTimelineId trackId,
	VansTimelineId sectionId,
	VansTimelineTick sourceDeltaTicks)
{
	VansTimelineTrack* track = FindTrack(trackId);
	VansTimelineSection* section = track ? FindSection(*track, sectionId) : nullptr;
	if (!section) return Failure("Timeline section does not exist");
	if (track->locked || section->locked) return Failure("Timeline section is locked");
	if (section->sourceInTick < 0) return Failure("Timeline source in-point is invalid");
	const auto appliedDelta = std::max(sourceDeltaTicks, -section->sourceInTick);
	const auto lastTick = std::numeric_limits<VansTimelineTick>::max();
	if (appliedDelta > lastTick - section->sourceInTick ||
		(section->sourceOutTick >= 0 &&
			(appliedDelta < -section->sourceOutTick || appliedDelta > lastTick - section->sourceOutTick)))
		return Failure("Timeline source interval is outside the tick range");
	const auto sourceStart = section->sourceInTick + appliedDelta;
	if (section->sourceOutTick <= section->sourceInTick && section->durationTicks - 1 > lastTick - sourceStart)
		return Failure("Timeline source interval is outside the tick range");
	section->sourceInTick = sourceStart;
	if (section->sourceOutTick >= 0)
		section->sourceOutTick += appliedDelta;
	return FinishMutation(sectionId);
}

TimelineEditResult VansTimelineEditService::RippleMoveSection(
	VansTimelineId trackId,
	VansTimelineId sectionId,
	VansTimelineTick startTick)
{
	VansTimelineTrack* track = FindTrack(trackId);
	VansTimelineSection* section = track ? FindSection(*track, sectionId) : nullptr;
	if (!section) return Failure("Timeline section does not exist");
	if (track->locked || section->locked) return Failure("Timeline section is locked");
	const VansTimelineTick oldStart = section->startTick;
	const VansTimelineTick oldEnd = oldStart + section->durationTicks;
	const VansTimelineTick nextStart = std::clamp(startTick, VansTimelineTick{ 0 },
		m_Asset.durationTicks - section->durationTicks);
	const VansTimelineTick delta = nextStart - oldStart;
	if (auto error = ShiftFollowingSections(*track, sectionId, oldEnd, delta, m_Asset.durationTicks); !error.empty())
		return Failure(std::move(error));
	section->startTick = nextStart;
	return FinishMutation(sectionId);
}

TimelineEditResult VansTimelineEditService::TrimSection(
	VansTimelineId trackId,
	VansTimelineId sectionId,
	VansTimelineTick startTick,
	VansTimelineTick durationTicks)
{
	VansTimelineTrack* track = FindTrack(trackId);
	VansTimelineSection* section = track ? FindSection(*track, sectionId) : nullptr;
	if (!section || durationTicks <= 0) return Failure("Timeline section trim is invalid");
	if (track->locked || section->locked) return Failure("Timeline section is locked");
	const auto nextStart = std::clamp(startTick, VansTimelineTick{0}, m_Asset.durationTicks - 1);
	const auto nextDuration = std::min(durationTicks, m_Asset.durationTicks - nextStart);
	const auto sourceOffset = ShiftedSourceOffset(*section, nextStart - section->startTick);
	const auto sourceEnd = RetimeSourceEnd(*section);
	if (!sourceOffset || !sourceEnd) return Failure("Timeline source interval is outside the tick range");
	section->startTick = nextStart;
	section->durationTicks = nextDuration;
	section->sourceOffsetTicks = *sourceOffset;
	section->sourceOutTick = *sourceEnd;
	return FinishMutation(sectionId);
}

TimelineEditResult VansTimelineEditService::RippleTrimSection(
	VansTimelineId trackId,
	VansTimelineId sectionId,
	VansTimelineTick startTick,
	VansTimelineTick durationTicks)
{
	VansTimelineTrack* track = FindTrack(trackId);
	VansTimelineSection* section = track ? FindSection(*track, sectionId) : nullptr;
	if (!section || durationTicks <= 0) return Failure("Timeline ripple trim is invalid");
	if (track->locked || section->locked) return Failure("Timeline section is locked");
	const VansTimelineTick oldEnd = section->startTick + section->durationTicks;
	const VansTimelineTick oldStart = section->startTick;
	const VansTimelineTick nextStart = std::clamp(startTick, VansTimelineTick{ 0 }, m_Asset.durationTicks - 1);
	const VansTimelineTick nextDuration = std::min(durationTicks, m_Asset.durationTicks - nextStart);
	const VansTimelineTick nextEnd = nextStart + nextDuration;
	const VansTimelineTick rippleDelta = nextEnd - oldEnd;
	const auto sourceOffset = ShiftedSourceOffset(*section, nextStart - oldStart);
	const auto sourceEnd = RetimeSourceEnd(*section);
	if (!sourceOffset || !sourceEnd) return Failure("Timeline source interval is outside the tick range");
	if (auto error = ShiftFollowingSections(*track, sectionId, oldEnd, rippleDelta, m_Asset.durationTicks); !error.empty())
		return Failure(std::move(error));
	section->startTick = nextStart;
	section->durationTicks = nextDuration;
	section->sourceOffsetTicks = *sourceOffset;
	section->sourceOutTick = *sourceEnd;
	return FinishMutation(sectionId);
}

const VansTimelineSection& VansTimelineEditService::SectionAtInteractionStart(
	const VansTimelineId& trackId, const VansTimelineSection& section) const
{
	if (!m_InteractionSnapshot) return section;
	const auto track = std::find_if(m_InteractionSnapshot->tracks.begin(), m_InteractionSnapshot->tracks.end(),
		[&](const auto& item) { return item.id == trackId; });
	if (track == m_InteractionSnapshot->tracks.end()) return section;
	const auto original = std::find_if(track->sections.begin(), track->sections.end(),
		[&](const auto& item) { return item.id == section.id; });
	return original == track->sections.end() ? section : *original;
}

bool VansTimelineEditService::CanRetimeSection(
	const VansTimelineTrack& track, const VansTimelineSection& section) const
{
	const auto* extension = m_TrackExtensions ? m_TrackExtensions->Resolve(track.type.typeId) : nullptr;
	return extension && VansHasTimelineFlag(extension->flags, VansTimelineTrackFlags::Continuous) &&
		!VansHasTimelineFlag(extension->flags, VansTimelineTrackFlags::PointEdge) &&
		!track.locked && !section.locked && RetimeSourceEnd(section).has_value();
}

TimelineEditResult VansTimelineEditService::ScaleSection(
	VansTimelineId trackId, VansTimelineId sectionId, VansTimelineTick durationTicks)
{
	auto* track = FindTrack(trackId);
	auto* section = track ? FindSection(*track, sectionId) : nullptr;
	if (!section || !CanRetimeSection(*track, *section))
		return Failure("Timeline scale requires an unlocked continuous section with a valid source interval");
	auto next = SectionAtInteractionStart(trackId, *section);
	const auto sourceEnd = RetimeSourceEnd(next);
	if (!sourceEnd || durationTicks <= 0 || durationTicks > m_Asset.durationTicks - next.startTick)
		return Failure("Timeline scaled duration is outside the asset");
	if (durationTicks != next.durationTicks)
	{
		const long double scale = static_cast<long double>(durationTicks) / next.durationTicks;
		const auto rate = static_cast<double>(next.playRate / scale);
		if (!std::isfinite(rate) || rate <= 0.0)
			return Failure("Timeline scaled play rate is outside the supported range");
		const auto scaleTick = [&](VansTimelineTick tick)
		{
			const auto rounded = std::round(static_cast<long double>(tick) * scale);
			if (rounded <= 0) return VansTimelineTick{0};
			if (rounded >= static_cast<long double>(durationTicks)) return durationTicks;
			return static_cast<VansTimelineTick>(rounded);
		};
		next.sourceOutTick = *sourceEnd;
		next.playRate = rate;
		next.durationTicks = durationTicks;
		next.easeInTicks = scaleTick(next.easeInTicks);
		next.easeOutTicks = scaleTick(next.easeOutTicks);
		for (auto& range : next.ranges)
		{
			range.startTick = std::min(scaleTick(range.startTick), durationTicks - 1);
			range.endTick = std::max(range.startTick + 1, scaleTick(range.endTick));
		}
	}
	*section = std::move(next);
	return FinishMutation(sectionId);
}

TimelineEditResult VansTimelineEditService::LoopExtendSection(
	VansTimelineId trackId, VansTimelineId sectionId, VansTimelineTick durationTicks)
{
	auto* track = FindTrack(trackId);
	auto* section = track ? FindSection(*track, sectionId) : nullptr;
	if (!section || !CanRetimeSection(*track, *section))
		return Failure("Timeline loop extension requires an unlocked continuous section with a valid source interval");
	auto next = SectionAtInteractionStart(trackId, *section);
	const auto sourceEnd = RetimeSourceEnd(next);
	if (!sourceEnd || durationTicks < next.durationTicks || durationTicks > m_Asset.durationTicks - next.startTick)
		return Failure("Timeline loop extension must end inside the asset and at or after the current section end");
	if (durationTicks != next.durationTicks)
	{
		next.sourceOutTick = *sourceEnd;
		next.durationTicks = durationTicks;
		if (next.loopMode == VansTimelineLoopMode::None)
		{
			next.loopMode = VansTimelineLoopMode::Loop;
			next.loopCount = 1;
		}
		const auto last = VansTimelineSectionTimeMapper::Map(next.startTick + durationTicks - 1, next.startTick,
			durationTicks, next.sourceInTick, next.sourceOutTick, next.playRate, next.reverse,
			next.loopMode, std::numeric_limits<std::int32_t>::max(), next.sourceOffsetTicks);
		if (!last.active) return Failure("Timeline loop extension exceeds the supported source tick range or loop count");
		next.loopCount = std::max(next.loopCount, last.loopIndex + 1);
	}
	*section = std::move(next);
	return FinishMutation(sectionId);
}

bool VansTimelineEditService::CanSplitSection(const VansTimelineTrack& track,
	const VansTimelineSection& section, VansTimelineTick splitTick) const
{
	if (!CanRetimeSection(track, section) || splitTick <= section.startTick) return false;
	const auto left = splitTick - section.startTick;
	if (left >= section.durationTicks || left < section.easeInTicks ||
		section.durationTicks - left < section.easeOutTicks || !ShiftedSourceOffset(section, left)) return false;
	const auto mapped = VansTimelineSectionTimeMapper::Map(splitTick, section.startTick, section.durationTicks,
		section.sourceInTick, section.sourceOutTick, section.playRate, section.reverse, section.loopMode,
		section.loopCount, section.sourceOffsetTicks);
	return mapped.active;
}

TimelineEditResult VansTimelineEditService::SplitSection(
	VansTimelineId trackId,
	VansTimelineId sectionId,
	VansTimelineTick splitTick)
{
	VansTimelineTrack* track = FindTrack(trackId);
	VansTimelineSection* section = track ? FindSection(*track, sectionId) : nullptr;
	if (!section || !CanSplitSection(*track, *section, splitTick))
		return Failure("Timeline split requires an unlocked continuous section and a tick inside its active source and fade boundaries");
	const auto leftLength = splitTick - section->startTick;
	const auto sourceEnd = section->sourceOutTick > section->sourceInTick
		? section->sourceOutTick : section->sourceInTick + section->durationTicks;
	// 两段沿用原曲线。切点之外的关键帧也可能参与插值。
	VansTimelineSection right = *section;
	RegenerateSectionIds(right);
	right.name += " Split";
	right.durationTicks -= leftLength;
	right.sourceOffsetTicks = *ShiftedSourceOffset(*section, leftLength);
	right.sourceOutTick = sourceEnd;
	right.startTick = splitTick;
	right.easeInTicks = 0;
	right.preRollTicks = 0;
	section->durationTicks = leftLength;
	section->sourceOutTick = sourceEnd;
	section->easeOutTicks = 0;
	section->postRollTicks = 0;
	for (auto& range : section->ranges) range.endTick = std::min(range.endTick, leftLength);
	section->ranges.erase(std::remove_if(section->ranges.begin(), section->ranges.end(),
		[](const auto& range) { return range.startTick >= range.endTick; }), section->ranges.end());
	for (auto& range : right.ranges)
	{
		range.startTick = std::max<VansTimelineTick>(0, range.startTick - leftLength);
		range.endTick -= leftLength;
	}
	right.ranges.erase(std::remove_if(right.ranges.begin(), right.ranges.end(),
		[](const auto& range) { return range.startTick >= range.endTick; }), right.ranges.end());
	const VansTimelineId id = right.id;
	track->sections.push_back(std::move(right));
	return FinishMutation(id);
}

TimelineEditResult VansTimelineEditService::DuplicateSection(
	VansTimelineId trackId,
	VansTimelineId sectionId,
	VansTimelineTick offsetTicks)
{
	VansTimelineTrack* track = FindTrack(trackId);
	VansTimelineSection* section = track ? FindSection(*track, sectionId) : nullptr;
	if (!section) return Failure("Timeline section does not exist");
	return PasteSection(std::move(trackId), *section, section->startTick + offsetTicks);
}

TimelineEditResult VansTimelineEditService::PasteSection(
	VansTimelineId trackId,
	VansTimelineSection section,
	VansTimelineTick startTick)
{
	VansTimelineTrack* track = FindTrack(trackId);
	if (!track) return Failure("Timeline track does not exist");
	if (track->locked) return Failure("Timeline track is locked");
	if (section.durationTicks <= 0 || section.durationTicks > m_Asset.durationTicks)
		return Failure("Timeline pasted section duration is invalid");
	RegenerateSectionIds(section);
	section.name = section.name.empty() ? track->name + " Copy" : section.name + " Copy";
	section.startTick = std::clamp(startTick, VansTimelineTick{ 0 }, m_Asset.durationTicks - section.durationTicks);
	const VansTimelineId id = section.id;
	track->sections.push_back(std::move(section));
	return FinishMutation(id);
}

TimelineEditResult VansTimelineEditService::PasteTrack(VansTimelineTrack track)
{
	track.id = NewStableId();
	track.order = static_cast<std::int32_t>(m_Asset.tracks.size());
	for (auto& section : track.sections) RegenerateSectionIds(section);
	const auto id = track.id;
	m_Asset.tracks.push_back(std::move(track));
	return FinishMutation(id);
}

TimelineEditResult VansTimelineEditService::MoveTrack(
	VansTimelineId trackId,
	VansTimelineId groupId,
	VansTimelineId beforeTrackId)
{
	if (IsLockedObject(m_Asset, trackId)) return Failure("Timeline track is locked");
	if (!groupId.empty() && std::none_of(m_Asset.groups.begin(), m_Asset.groups.end(),
		[&](const auto& group) { return group.id == groupId; }))
		return Failure("Timeline target group does not exist");
	const auto source = std::find_if(m_Asset.tracks.begin(), m_Asset.tracks.end(),
		[&](const auto& track) { return track.id == trackId; });
	if (source == m_Asset.tracks.end()) return Failure("Timeline track does not exist");
	if (!beforeTrackId.empty())
	{
		const auto before = std::find_if(m_Asset.tracks.begin(), m_Asset.tracks.end(),
			[&](const auto& track) { return track.id == beforeTrackId; });
		if (before == m_Asset.tracks.end()) return Failure("Timeline reorder target does not exist");
		groupId = before->groupId;
	}
	VansTimelineTrack moved = std::move(*source);
	m_Asset.tracks.erase(source);
	moved.groupId = std::move(groupId);
	const auto target = beforeTrackId.empty() ? m_Asset.tracks.end() :
		std::find_if(m_Asset.tracks.begin(), m_Asset.tracks.end(),
			[&](const auto& track) { return track.id == beforeTrackId; });
	m_Asset.tracks.insert(target, std::move(moved));
	for (std::size_t index = 0; index < m_Asset.tracks.size(); ++index)
		m_Asset.tracks[index].order = static_cast<std::int32_t>(index);
	return FinishMutation(trackId);
}

TimelineEditResult VansTimelineEditService::SetTrackLocked(VansTimelineId trackId, bool locked)
{
	VansTimelineTrack* track = FindTrack(trackId);
	if (!track) return Failure("Timeline track does not exist");
	track->locked = locked;
	return FinishMutation(std::move(trackId));
}

TimelineEditResult VansTimelineEditService::RemoveObject(const VansTimelineId& objectId)
{
	if (IsLockedObject(m_Asset, objectId)) return Failure("Timeline object is locked");
	for (VansTimelineTrack& track : m_Asset.tracks)
	{
		for (VansTimelineSection& section : track.sections)
		{
			for (VansTimelineChannel& channel : section.channels)
			{
				const auto key = std::remove_if(channel.keys.begin(), channel.keys.end(),
					[&](const auto& item) { return item.id == objectId; });
				if (key != channel.keys.end()) { channel.keys.erase(key, channel.keys.end()); return FinishMutation(); }
			}
			const auto channel = std::remove_if(section.channels.begin(), section.channels.end(),
				[&](const auto& item) { return item.id == objectId; });
			if (channel != section.channels.end()) { section.channels.erase(channel, section.channels.end()); return FinishMutation(); }
		}
		const auto section = std::remove_if(track.sections.begin(), track.sections.end(),
			[&](const auto& item) { return item.id == objectId; });
		if (section != track.sections.end()) { track.sections.erase(section, track.sections.end()); return FinishMutation(); }
	}
	const auto track = std::remove_if(m_Asset.tracks.begin(), m_Asset.tracks.end(),
		[&](const auto& item) { return item.id == objectId; });
	if (track != m_Asset.tracks.end()) { m_Asset.tracks.erase(track, m_Asset.tracks.end()); return FinishMutation(); }
	const auto group = std::remove_if(m_Asset.groups.begin(), m_Asset.groups.end(),
		[&](const auto& item) { return item.id == objectId; });
	if (group != m_Asset.groups.end()) { m_Asset.groups.erase(group, m_Asset.groups.end()); return FinishMutation(); }
	const auto binding = std::remove_if(m_Asset.bindings.begin(), m_Asset.bindings.end(),
		[&](const auto& item) { return item.id == objectId; });
	if (binding != m_Asset.bindings.end()) { m_Asset.bindings.erase(binding, m_Asset.bindings.end()); return FinishMutation(); }
	const auto marker = std::remove_if(m_Asset.markers.begin(), m_Asset.markers.end(),
		[&](const auto& item) { return item.id == objectId; });
	if (marker != m_Asset.markers.end()) { m_Asset.markers.erase(marker, m_Asset.markers.end()); return FinishMutation(); }
	return Failure("Timeline object does not exist");
}

TimelineEditResult VansTimelineEditService::ReplaceAsset(VansTimelineAsset asset)
{
	m_Asset = std::move(asset);
	return FinishMutation();
}

bool VansTimelineEditService::IsDirty() const
{
	return m_Document && (m_Document->IsDirty() || IsInteracting() || m_DraftConflict);
}

bool VansTimelineEditService::CanUndo() const
{
	return m_Document && VansAssetDocumentEditService::CanUndo(m_Document->sourceDocument);
}

bool VansTimelineEditService::CanRedo() const
{
	return m_Document && VansAssetDocumentEditService::CanRedo(m_Document->sourceDocument);
}
}
