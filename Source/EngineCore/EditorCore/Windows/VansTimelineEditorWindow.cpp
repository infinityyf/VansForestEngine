#include "../VansEditorShellCommandController.h"
#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "../VansEditorConfiguration.h"
#include "../VansEditorSelectionService.h"
#include "../VansEditorWindow.h"
#include "../VansSceneObjectReferenceResolver.h"
#include "VansTimelineEditorWindow.h"
#include "VansInspectorValueControls.h"
#include "../../EngineAPILayer/Public/IAssetEditorAPI.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"

#include "../Timeline/VansTimelineTrackDescriptorRegistry.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../SceneCore/VansComponentTypeCatalog.h"
#include "../../TimelineCore/VansTimelineSerialization.h"
#include "../../TimelineCore/VansTimelineSourceSchema.h"
#include "../../TimelineRuntime/VansTimelineEvaluator.h"

#include <imgui.h>
#include "misc/cpp/imgui_stdlib.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>
#include <type_traits>

namespace VansGraphics
{
namespace
{
using Vans::VansTimelineBindingKind;
using Vans::VansTimelineTick;

Vans::VansTimelineSectionTimeMap MapSectionTick(const Vans::VansTimelineSection& section, VansTimelineTick tick)
{
	return Vans::VansTimelineSectionTimeMapper::Map(
		std::clamp(tick, section.startTick, section.startTick + section.durationTicks - 1),
		section.startTick, section.durationTicks, section.sourceInTick, section.sourceOutTick,
		section.playRate, section.reverse, section.loopMode, section.loopCount, section.sourceOffsetTicks);
}

template <typename Visitor>
void VisitProjectedKeys(const Vans::VansTimelineSection& section, const Vans::VansTimelineChannel& channel,
	VansTimelineTick visibleStart, VansTimelineTick visibleEnd, double pixelsPerTick, Visitor visit)
{
	if (channel.keys.empty() || section.sourceInTick < 0 || section.durationTicks <= 0 ||
		section.playRate <= 0.0 || !std::isfinite(section.playRate) ||
		section.sourceOffsetTicks < 0 || !std::isfinite(section.sourceOffsetTicks)) return;
	if (visibleEnd < section.startTick || visibleStart >= section.startTick + section.durationTicks) return;
	const auto first = std::max(visibleStart, section.startTick) - section.startTick;
	const auto last = std::min(visibleEnd - section.startTick, section.durationTicks - 1);
	const auto sourceSpan = section.sourceOutTick > section.sourceInTick
		? section.sourceOutTick - section.sourceInTick : section.durationTicks;
	const auto loopMode = section.loopMode;
	const auto loopCount = loopMode == Vans::VansTimelineLoopMode::None ? 1 : std::max(1, section.loopCount);
	const long double cycleTicks = static_cast<long double>(sourceSpan) / section.playRate;
	const auto visibleLoop = [&](VansTimelineTick local)
	{
		const auto mapped = MapSectionTick(section, section.startTick + local);
		return static_cast<std::int64_t>(mapped.active ? mapped.loopIndex : loopCount);
	};
	const auto endLoop = std::min<std::int64_t>(visibleLoop(last), loopCount - 1);
	// Dense repeats share pixels. Visit at most one occurrence per pixel in that case.
	const auto stride = static_cast<std::int64_t>(std::clamp<long double>(
		std::ceil(1.0L / (pixelsPerTick * cycleTicks)), 1.0L, loopCount));
	for (auto loop = visibleLoop(first); loop <= endLoop; loop += stride)
	{
		const long double phaseTime = static_cast<long double>(section.sourceOffsetTicks) / section.playRate;
		const long double loopStart = loop * cycleTicks - phaseTime;
		const auto firstTick = std::ceil(Vans::VansTimelineSectionTimeMapper::SnapTickBoundary(
			loopStart, std::abs(loop * cycleTicks) + std::abs(phaseTime)));
		const auto endTick = std::min<long double>(std::ceil(Vans::VansTimelineSectionTimeMapper::SnapTickBoundary(
			(loop + 1) * cycleTicks - phaseTime, std::abs((loop + 1) * cycleTicks) + std::abs(phaseTime))), section.durationTicks);
		if (firstTick >= endTick) continue;
		const bool reversed = section.reverse != (loopMode == Vans::VansTimelineLoopMode::PingPong && loop % 2);
		for (const auto& key : channel.keys)
		{
			const auto sourceOffset = key.tick - section.sourceInTick;
			if (sourceOffset < 0 || sourceOffset >= sourceSpan) continue;
			const auto offset = reversed ? sourceSpan - 1 - sourceOffset : sourceOffset;
			const long double offsetTime = static_cast<long double>(offset) / section.playRate;
			const auto position = Vans::VansTimelineSectionTimeMapper::SnapTickBoundary(loopStart + offsetTime,
				std::abs(loop * cycleTicks) + std::abs(phaseTime) + std::abs(offsetTime));
			if (position >= endTick) continue;
			const auto projected = std::min(std::ceil(position), endTick - 1);
			if (projected >= first && projected <= last)
				visit(key, section.startTick + static_cast<VansTimelineTick>(projected));
		}
	}
}

VansTimelineBindingKind ComponentBindingKind(const Vans::VansComponentTypeDescriptor& type)
{
	return type.runtimeTypeId == Vans::VansRuntimeComponentType_UI
		? VansTimelineBindingKind::UIComponent : VansTimelineBindingKind::SceneComponent;
}

std::optional<Vans::VansTimelineBinding> PickSelectedEntityComponent(const char* id, const char* caption,
	const Vans::VansTimelineBinding* current = nullptr)
{
	const auto* document = VansEditorWindow::GetSceneDocument();
	const auto& entityGuid = Vans::VansEditorSelectionService::Get().EntityGuid();
	if (!document) return std::nullopt;
	ImGui::BeginDisabled(entityGuid.empty());
	std::optional<Vans::VansTimelineBinding> result;
	if (VansEditorWidgets::VansPropertyCombo combo(id, u8"选择组件", 0, caption); combo)
	{
		const auto* currentType = current ? Vans::VansComponentTypeCatalog::Find(current->componentType) : nullptr;
		bool available = false;
		for (const auto& handle : Vans::ListSceneObjectComponents(*document, entityGuid))
		{
			const auto* type = Vans::VansComponentTypeCatalog::Find(handle.componentType);
			if (!type || type->runtimeTypeId == Vans::VansInvalidComponentTypeId) continue;
			const auto kind = ComponentBindingKind(*type);
			if (current && ((current->kind == VansTimelineBindingKind::UIComponent &&
				kind != VansTimelineBindingKind::UIComponent) ||
				(currentType && currentType->runtimeTypeId != type->runtimeTypeId)))
				continue;
			available = true;
			const bool selected = current && current->componentGuid == handle.componentGuid &&
				current->targetGuid == handle.entityGuid && current->scenePathHint.empty();
			const auto label = handle.displayName + "###" + handle.componentGuid;
			if (ImGui::Selectable(label.c_str(), selected) && !selected)
			{
				Vans::VansTimelineBinding target;
				target.kind = kind;
				target.targetGuid = handle.entityGuid;
				target.componentGuid = handle.componentGuid;
				target.componentType = type->runtimeKey;
				target.displayName = handle.displayName;
				result = std::move(target);
			}
		}
		if (!available) ImGui::TextDisabled(u8"当前选中实体没有匹配组件");
	}
	ImGui::EndDisabled();
	return result;
}

bool DrawTextProperty(const char* caption, const char* id, std::string& value)
{
	return VansEditorWidgets::PropertyRow(caption, [&] { return ImGui::InputText(id, &value); });
}

bool DrawTickProperty(const char* caption, const char* id, Vans::VansTimelineTick& value)
{
	return VansEditorWidgets::PropertyRow(caption, [&]
	{
		return ImGui::InputScalar(id, ImGuiDataType_S64, &value, nullptr, nullptr, nullptr,
			ImGuiInputTextFlags_EnterReturnsTrue);
	});
}

bool DrawEnumProperty(const char* caption, const char* id,
	const std::vector<std::string>& options, std::string& value)
{
	bool changed = false;
	if (VansEditorWidgets::VansPropertyCombo combo(id, value.c_str(), 0, caption); combo)
		for (const auto& option : options)
		{
			const bool selected = option == value;
			if (ImGui::Selectable(option.c_str(), selected) && !selected)
			{
				value = option;
				changed = true;
			}
			if (selected) ImGui::SetItemDefaultFocus();
		}
	return changed;
}

Vans::VansTimelineValue DefaultValue(Vans::VansTimelineValueType type)
{
	switch (type)
	{
	case Vans::VansTimelineValueType::Bool: return false;
	case Vans::VansTimelineValueType::Int32: return std::int32_t{ 0 };
	case Vans::VansTimelineValueType::Int64: return std::int64_t{ 0 };
	case Vans::VansTimelineValueType::Float: return 0.0f;
	case Vans::VansTimelineValueType::Double: return 0.0;
	case Vans::VansTimelineValueType::Enum:
	case Vans::VansTimelineValueType::String: return std::string{};
	case Vans::VansTimelineValueType::Vec2: return Vans::VansTimelineVec2{};
	case Vans::VansTimelineValueType::Vec3: return Vans::VansTimelineVec3{};
	case Vans::VansTimelineValueType::Vec4: return Vans::VansTimelineVec4{};
	case Vans::VansTimelineValueType::Quaternion: return Vans::VansTimelineQuaternion{};
	case Vans::VansTimelineValueType::ColorLinear: return Vans::VansTimelineColorLinear{};
	case Vans::VansTimelineValueType::ColorSrgb: return Vans::VansTimelineColorSrgb{};
	case Vans::VansTimelineValueType::ObjectReference: return Vans::VansTimelineObjectReference{};
	case Vans::VansTimelineValueType::Struct:
		return Vans::VansTimelineStructValue{};
	default: return std::monostate{};
	}
}

const char* InterpolationName(Vans::VansTimelineInterpolation interpolation)
{
	switch (interpolation)
	{
	case Vans::VansTimelineInterpolation::Constant: return "Constant";
	case Vans::VansTimelineInterpolation::Linear: return "Linear";
	case Vans::VansTimelineInterpolation::Auto: return "Auto";
	case Vans::VansTimelineInterpolation::ClampedAuto: return "Clamped Auto";
	case Vans::VansTimelineInterpolation::Cubic: return "Cubic";
	case Vans::VansTimelineInterpolation::Bezier: return "Bezier";
	case Vans::VansTimelineInterpolation::Slerp: return "Slerp";
	default: return "Auto";
	}
}

ImU32 TrackColor(const Vans::VansTimelineTrack& track, bool selected, bool muted = false)
{
	ImVec4 color(track.display.color[0], track.display.color[1], track.display.color[2],
		muted ? 0.32f : track.display.color[3]);
	if (selected)
	{
		color.x = std::min(1.0f, color.x * 1.30f + 0.08f);
		color.y = std::min(1.0f, color.y * 1.30f + 0.08f);
		color.z = std::min(1.0f, color.z * 1.30f + 0.08f);
	}
	return ImGui::GetColorU32(VansEditorTheme::FromSRGB(color));
}

ImU32 ChannelColor(const Vans::VansTimelineTrack& track, bool selected)
{
	ImVec4 color(track.display.color[0], track.display.color[1], track.display.color[2], 0.75f);
	if (selected) return VansEditorTheme::ColorU32(VansEditorColor::Warning);
	return ImGui::GetColorU32(VansEditorTheme::FromSRGB(color));
}
float MarkerPanelHeight(std::size_t count)
{
	return count ? std::min(ImGui::GetContentRegionAvail().y*0.25f,
		ImGui::GetFrameHeightWithSpacing()*static_cast<float>(std::min<std::size_t>(count+1,5))) : 0.0f;
}
}

void VansTimelineEditorWindow::Open(const std::string& timelinePath, std::string ownerEntityGuid)
{
	Close();
	m_Path = timelinePath;
	m_InstanceOwnerGuid = std::move(ownerEntityGuid);
	const Vans::TimelineEditResult result = m_Edit.Open(m_Path);
	m_IsOpen = result.success;
	m_RevealWorkspace = m_IsOpen;
	if (m_IsOpen)
		m_TrackDescriptors = Vans::VansTimelineTrackDescriptorRegistry::Build(m_Edit.TrackExtensions());
	m_Selection = {};
	m_CanvasDrag = {};
	m_Playhead = 0;
	m_ViewStart = 0;
	m_VerticalScroll = 0.0f;
	m_OutlinerAppliedScroll.reset();
	m_CanvasAppliedScroll.reset();
	if (m_IsOpen)
	{
		const auto duration = std::max<Vans::VansTimelineTick>(1, m_Edit.Asset().durationTicks);
		m_PixelsPerTick = std::clamp(640.0 / static_cast<double>(duration), 0.0002, 8.0);
	}
	if (!result) SetError(result.message);
}

void VansTimelineEditorWindow::Close()
{
	m_Preview.RestoreAndDetach();
	m_Edit.CancelInteraction();
	m_IsOpen = false;
	m_RevealWorkspace = false;
	m_ActiveAPI = nullptr;
	m_PlayModeAPI = nullptr;
	m_Path.clear();
	m_LastError.clear();
	m_AssetReferenceSearch.clear();
	m_StructuredValueDraft.clear();
	m_StructuredValueError.clear();
	m_CollapsedTracks.clear();
	m_TrackDescriptors.clear();
	m_TrackClipboard.reset();
	m_SectionClipboard.reset();
	m_CanvasDrag = {};
}

void VansTimelineEditorWindow::SetError(std::string message) { m_LastError = std::move(message); }

void VansTimelineEditorWindow::SynchronizeVerticalScroll(std::optional<float>& appliedScroll)
{
	const float actual = ImGui::GetScrollY();
	const float maximum = ImGui::GetScrollMaxY();
	m_VerticalScroll = std::clamp(m_VerticalScroll, 0.0f, maximum);
	// 只合并本列相对上次同步目标的输入增量，另一列尚未应用的旧位置不能覆盖共享位置。
	if (appliedScroll)
		m_VerticalScroll = std::clamp(m_VerticalScroll + actual - std::clamp(*appliedScroll, 0.0f, maximum), 0.0f, maximum);
	if (actual != m_VerticalScroll) ImGui::SetScrollY(m_VerticalScroll);
	appliedScroll = m_VerticalScroll;
}

bool VansTimelineEditorWindow::EnsurePreview()
{
	if (!m_ActiveAPI || !m_PlayModeAPI ||
		m_PlayModeAPI->GetPlayState() != Vans::EditorAPI::EnginePlayState::Edit) return false;
	if (m_Preview.State() != Vans::VansTimelinePreviewState::Detached &&
		m_Preview.State() != Vans::VansTimelinePreviewState::Faulted) return true;
	std::string error;
	if (m_Preview.Attach(*m_ActiveAPI, m_Edit.Asset(), m_Path, m_InstanceOwnerGuid,
		m_PreviewSafeEvents, m_IncludeSubTimelines, 1, false, error)) return true;
	SetError(std::move(error));
	return false;
}

void VansTimelineEditorWindow::RefreshPreview()
{
	if (m_Preview.State() == Vans::VansTimelinePreviewState::Detached) return;
	std::string error;
	if (!m_Preview.Refresh(m_Edit.Asset(), error)) SetError(std::move(error));
}

void VansTimelineEditorWindow::ReloadWorkingCopy()
{
	const auto result = m_Edit.Reload();
	if (!result) { SetError(result.message); return; }
	m_CanvasDrag = {};
	m_Selection = {};
	m_Playhead = std::clamp(m_Playhead, m_Edit.Asset().playbackRange.startTick,
		m_Edit.Asset().playbackRange.endTick);
	ApplyEditResult(result);
}

bool VansTimelineEditorWindow::ApplyEditResult(const Vans::TimelineEditResult& result)
{
	if (!result) { SetError(result.message); return false; }
	m_LastError = result.previewError.empty() ? std::string{} : "Timeline draft updated. " + result.previewError;
	RefreshPreview();
	return true;
}

void VansTimelineEditorWindow::SeekPreview(Vans::VansTimelineTick tick)
{
	m_Playhead = std::clamp(tick, m_Edit.Asset().playbackRange.startTick,
		m_Edit.Asset().playbackRange.endTick);
	if (!EnsurePreview()) return;
	std::string error;
	if (!m_Preview.Seek(m_Playhead, error)) SetError(std::move(error));
}

bool VansTimelineEditorWindow::ApplyAsset(Vans::VansTimelineAsset asset)
{
	return ApplyEditResult(m_Edit.ReplaceAsset(std::move(asset)));
}

template<class Asset>
auto* VansTimelineEditorWindow::FindTrack(Asset& asset) const
{
	const auto& id = m_Selection.kind == SelectionKind::Track
		? m_Selection.id : m_Selection.trackId;
	const auto found = std::find_if(asset.tracks.begin(), asset.tracks.end(),
		[&](const auto& track) { return track.id == id; });
	return found == asset.tracks.end() ? nullptr : &*found;
}

template<class Asset>
auto* VansTimelineEditorWindow::FindSection(Asset& asset) const
{
	auto* track = FindTrack(asset);
	const auto& id = m_Selection.kind == SelectionKind::Section
		? m_Selection.id : m_Selection.sectionId;
	if (track)
	{
		const auto found = std::find_if(track->sections.begin(), track->sections.end(),
			[&](const auto& section) { return section.id == id; });
		if (found != track->sections.end()) return &*found;
	}
	return decltype(&asset.tracks.front().sections.front()){};
}

template<class Asset>
auto* VansTimelineEditorWindow::FindChannel(Asset& asset) const
{
	auto* section = FindSection(asset);
	return section && m_Selection.channelIndex < section->channels.size()
		? &section->channels[m_Selection.channelIndex] : nullptr;
}

template<class Asset>
auto* VansTimelineEditorWindow::FindKey(Asset& asset) const
{
	auto* channel = FindChannel(asset);
	if (channel)
	{
		const auto found = std::find_if(channel->keys.begin(), channel->keys.end(),
			[&](const auto& key) { return key.id == m_Selection.id; });
		if (found != channel->keys.end()) return &*found;
	}
	return decltype(&asset.tracks.front().sections.front().channels.front().keys.front()){};
}

std::vector<VansTimelineEditorWindow::TimelineRow> VansTimelineEditorWindow::BuildRows() const
{
	std::vector<TimelineRow> rows;
	const auto& tracks = m_Edit.Asset().tracks;
	for (std::size_t trackIndex = 0; trackIndex < tracks.size(); ++trackIndex)
	{
		rows.push_back({ TimelineRowKind::Track, trackIndex, 0, 0 });
		if (m_CollapsedTracks.find(tracks[trackIndex].id) != m_CollapsedTracks.end()) continue;
		for (std::size_t sectionIndex = 0; sectionIndex < tracks[trackIndex].sections.size(); ++sectionIndex)
		{
			rows.push_back({ TimelineRowKind::Section, trackIndex, sectionIndex, 0 });
			for (std::size_t channelIndex = 0;
				channelIndex < tracks[trackIndex].sections[sectionIndex].channels.size(); ++channelIndex)
				rows.push_back({ TimelineRowKind::Channel, trackIndex, sectionIndex, channelIndex });
		}
	}
	return rows;
}

double VansTimelineEditorWindow::TickToX(Vans::VansTimelineTick tick, double originX) const
{
	return originX + static_cast<double>(tick - m_ViewStart) * m_PixelsPerTick;
}

Vans::VansTimelineTick VansTimelineEditorWindow::XToTick(double x, double originX) const
{
	return m_ViewStart + static_cast<Vans::VansTimelineTick>(std::llround((x - originX) / m_PixelsPerTick));
}

std::string VansTimelineEditorWindow::FormatTick(Vans::VansTimelineTick tick) const
{
	return Vans::VansTimelineTime::FormatTimecode(tick, m_Edit.Asset().timebase, false);
}

Vans::VansTimelineTick VansTimelineEditorWindow::SnapTick(Vans::VansTimelineTick tick) const
{
	if (!m_SnapEnabled || ImGui::GetIO().KeyAlt) return tick;
	Vans::VansTimelineTick best = tick;
	Vans::VansTimelineTick distance = std::numeric_limits<Vans::VansTimelineTick>::max();
	const auto consider = [&](Vans::VansTimelineTick candidate)
	{
		const auto candidateDistance = std::llabs(candidate - tick);
		if (candidateDistance < distance) { best = candidate; distance = candidateDistance; }
	};
	const auto threshold = std::max<VansTimelineTick>(1,
		static_cast<VansTimelineTick>(8.0 / std::max(0.0002, m_PixelsPerTick)));
	consider(Vans::VansTimelineTime::FrameToTick(
		Vans::VansTimelineTime::TickToFrame(tick, m_Edit.Asset().timebase), m_Edit.Asset().timebase));
	consider(m_Playhead);
	for (const auto& marker : m_Edit.Asset().markers) consider(marker.tick);
	for (const auto& track : m_Edit.Asset().tracks)
		for (const auto& section : track.sections)
		{
			consider(section.startTick);
			consider(section.startTick + section.durationTicks);
			for (const auto& channel : section.channels)
				VisitProjectedKeys(section, channel, tick - threshold, tick + threshold, m_PixelsPerTick,
					[&](const auto&, VansTimelineTick projected) { consider(projected); });
		}
	consider(m_Edit.Asset().playbackRange.startTick);
	consider(m_Edit.Asset().playbackRange.endTick);
	return distance <= threshold ? best : tick;
}

void VansTimelineEditorWindow::DrawToolbar()
{
	if (m_PlayModeAPI && m_PlayModeAPI->GetPlayState() != Vans::EditorAPI::EnginePlayState::Edit &&
		m_Preview.State() != Vans::VansTimelinePreviewState::Detached)
	{
		m_Preview.RestoreAndDetach();
	}
	if (VansEditorWidgets::IconButton("Save",u8"保存 Timeline",VansEditorIcon::Save)) Save();
	ImGui::SameLine();
	if (VansEditorWidgets::IconButton("Undo",u8"撤销",VansEditorIcon::Undo)) ApplyHistory(false);
	ImGui::SameLine();
	if (VansEditorWidgets::IconButton("Redo",u8"重做",VansEditorIcon::Redo)) ApplyHistory(true);
	ImGui::SameLine();
	if (VansEditorWidgets::HistoryButton("Add Track", u8"添加轨道")) ImGui::OpenPopup("Timeline.AddTrack");
	DrawAddTrackMenu();
	ImGui::SameLine();
	const bool canAddKey = m_Selection.kind == SelectionKind::Channel || m_Selection.kind == SelectionKind::Key;
	ImGui::BeginDisabled(!canAddKey);
	if (VansEditorWidgets::HistoryButton("Add Key", u8"添加关键帧")) AddKeyAtPlayhead();
	ImGui::EndDisabled();
	ImGui::SameLine();
	if (VansEditorWidgets::HistoryButton("Add Marker", u8"添加标记"))
	{
		Vans::VansTimelineMarker marker;
		marker.tick = m_Playhead;
		marker.label = "Marker";
		const auto result = m_Edit.AddMarker(std::move(marker));
		if (ApplyEditResult(result)) m_Selection = { SelectionKind::Marker, result.objectId };
	}
	ImGui::SameLine();
	if (VansEditorWidgets::HistoryButton("Frame All", u8"显示全长"))
	{
		m_ViewStart = m_Edit.Asset().playbackRange.startTick;
		m_PixelsPerTick = std::clamp(static_cast<double>(m_LastCanvasWidth - 12.0f) /
			std::max<Vans::VansTimelineTick>(1, m_Edit.Asset().playbackRange.endTick -
			m_Edit.Asset().playbackRange.startTick), 0.0002, 8.0);
	}
	ImGui::SameLine();
	ImGui::Checkbox("Snap", &m_SnapEnabled);
	ImGui::SameLine();
	ImGui::BeginDisabled(m_PlayModeAPI->GetPlayState() != Vans::EditorAPI::EnginePlayState::Edit);
	const bool playing = m_Preview.State() == Vans::VansTimelinePreviewState::Playing;
	if (VansEditorWidgets::IconButton(playing ? "Pause" : "Play",playing ? u8"暂停预览" : u8"播放预览",
		playing ? VansEditorIcon::Pause : VansEditorIcon::Play))
	{
		const auto& range = m_Edit.Asset().playbackRange;
		const bool restart = !playing && m_Playhead >= range.endTick;
		if (restart) m_Preview.RestoreAndDetach();
		if (EnsurePreview())
		{
			std::string error;
			const auto start = restart ? range.startTick : std::max(m_Playhead, range.startTick);
			const bool success = playing ? m_Preview.Pause(error) : m_Preview.Play(start, error);
			if (!success) SetError(std::move(error));
			else
			{
				m_Playhead = m_Preview.CurrentTick();
				m_LastError.clear();
			}
		}
	}
	ImGui::SameLine();
	if (VansEditorWidgets::IconButton("Restore",u8"停止并恢复场景",VansEditorIcon::Stop)) m_Preview.RestoreAndDetach();
	ImGui::SameLine();
	bool previewOptionsChanged = ImGui::Checkbox("Safe events", &m_PreviewSafeEvents);
	ImGui::SameLine();
	previewOptionsChanged |= ImGui::Checkbox("SubTimelines", &m_IncludeSubTimelines);
	if (previewOptionsChanged && (m_Preview.State() != Vans::VansTimelinePreviewState::Detached))
	{
		std::string error;
		if (!m_Preview.SetOptions(m_PreviewSafeEvents, m_IncludeSubTimelines, error)) SetError(std::move(error));
	}
	ImGui::EndDisabled();
}

void VansTimelineEditorWindow::DrawAddTrackMenu()
{
	if (!ImGui::BeginPopup("Timeline.AddTrack")) return;
	const bool hasSelectedEntity = !Vans::VansEditorSelectionService::Get().EntityGuid().empty();
	const bool addBinding = VansEditorWidgets::MenuItem("Add selected entity binding", u8"添加选中实体绑定",
		nullptr, false, hasSelectedEntity);
	ImGui::Separator();
	std::map<std::string, std::vector<const Vans::VansTimelineTrackDescriptor*>> categories;
	for (const Vans::VansTimelineTrackDescriptor& descriptor : m_TrackDescriptors)
		categories[descriptor.category].push_back(&descriptor);
	std::optional<std::pair<Vans::VansTimelineTrackTypeId, Vans::VansTimelineId>> addTrack;
	std::optional<std::pair<Vans::VansTimelineId, std::string_view>> addProperty;
	for (const auto& [category, descriptors] : categories)
	{
		if (!ImGui::BeginMenu(category.empty() ? "Other" : category.c_str())) continue;
		for (const auto* descriptor : descriptors)
		{
			if (descriptor->binding == Vans::VansTimelineBindingRequirement::None)
			{
				if (VansEditorWidgets::MenuItem(descriptor->stableName.c_str(), descriptor->displayName.c_str()))
					addTrack = std::make_pair(descriptor->typeId, Vans::VansTimelineId{});
				continue;
			}
			if (!VansEditorWidgets::BeginMenu(descriptor->stableName.c_str(), descriptor->displayName.c_str())) continue;
			if (descriptor->binding == Vans::VansTimelineBindingRequirement::Optional &&
				VansEditorWidgets::MenuItem("No binding", u8"无绑定"))
				addTrack = std::make_pair(descriptor->typeId, Vans::VansTimelineId{});
			else if (m_Edit.Asset().bindings.empty() && descriptor->binding == Vans::VansTimelineBindingRequirement::Required)
				ImGui::TextDisabled(u8"先添加场景绑定");
			for (const auto& binding : m_Edit.Asset().bindings)
			{
				const char* caption = binding.displayName.empty() ? binding.id.c_str() : binding.displayName.c_str();
				if (descriptor->stableName == Vans::TimelineNames::Property)
				{
					const auto accessors = m_Edit.PropertyAccessorsForBinding(binding);
					if (VansEditorWidgets::BeginMenu(binding.id.c_str(), caption, !accessors.empty()))
					{
						for (const auto name : accessors)
							if (VansEditorWidgets::MenuItem(name.data(), name.data()))
								addProperty = std::make_pair(binding.id, name);
						ImGui::EndMenu();
					}
				}
				else if (VansEditorWidgets::MenuItem(binding.id.c_str(), caption))
					addTrack = std::make_pair(descriptor->typeId, binding.id);
			}
			ImGui::EndMenu();
		}
		ImGui::EndMenu();
	}
	ImGui::EndPopup();
	if (addBinding) AddSelectedEntityBinding();
	else if (addProperty)
	{
		const auto result = m_Edit.AddPropertyTrack(std::move(addProperty->first), addProperty->second);
		if (ApplyEditResult(result)) m_Selection = { SelectionKind::Track, result.objectId };
	}
	else if (addTrack)
	{
		const auto result = m_Edit.AddTrack(addTrack->first, std::move(addTrack->second));
		if (ApplyEditResult(result)) m_Selection = { SelectionKind::Track, result.objectId };
	}
}

void VansTimelineEditorWindow::AddSelectedEntityBinding()
{
	const auto& selection = Vans::VansEditorSelectionService::Get();
	Vans::VansTimelineBinding binding;
	binding.targetGuid = selection.EntityGuid();
	if (binding.targetGuid.empty()) return;
	const auto& active = selection.Snapshot().active;
	if (active.domain == Vans::EditorObjectDomain::SceneEntity) binding.displayName = active.displayName;
	AddBindingForTarget(std::move(binding));
}

void VansTimelineEditorWindow::AddBindingForTarget(Vans::VansTimelineBinding binding)
{
	const auto& bindings = m_Edit.Asset().bindings;
	const auto existing = std::find_if(bindings.begin(), bindings.end(), [&](const auto& entry)
	{
		if (entry.kind != binding.kind) return false;
		if (binding.kind == VansTimelineBindingKind::Asset) return entry.assetGuid == binding.assetGuid;
		if (!entry.scenePathHint.empty()) return false;
		if (binding.kind == VansTimelineBindingKind::SceneEntity)
			return entry.targetGuid == binding.targetGuid ||
				(binding.targetGuid == "owner" && entry.targetGuid.empty());
		return entry.targetGuid == binding.targetGuid && entry.componentGuid == binding.componentGuid;
	});
	if (existing != bindings.end())
	{
		m_Selection = { SelectionKind::Binding, existing->id };
		return;
	}
	const auto result = m_Edit.AddBinding(std::move(binding));
	if (ApplyEditResult(result)) m_Selection = { SelectionKind::Binding, result.objectId };
}

void VansTimelineEditorWindow::AddSectionAtPlayhead(const Vans::VansTimelineId& trackId)
{
	const auto& asset = m_Edit.Asset();
	const auto track = std::find_if(asset.tracks.begin(), asset.tracks.end(),
		[&](const auto& entry) { return entry.id == trackId; });
	if (track == asset.tracks.end() || track->locked) return;
	const auto* descriptor = Vans::VansTimelineTrackDescriptorRegistry::Find(m_TrackDescriptors, track->type);
	if (!descriptor || !descriptor->supportsSections) return;
	Vans::VansTimelineSection section;
	section.startTick = std::clamp(m_Playhead, Vans::VansTimelineTick{ 0 }, asset.durationTicks - 1);
	section.durationTicks = descriptor->pointOnly ? 1 :
		std::min(std::max<Vans::VansTimelineTick>(1, asset.durationTicks / 10),
			asset.durationTicks - section.startTick);
	const auto result = m_Edit.AddSection(trackId, std::move(section));
	if (ApplyEditResult(result)) m_Selection = { SelectionKind::Section, result.objectId, trackId };
}

void VansTimelineEditorWindow::AddKey(const Vans::VansTimelineId& trackId,
	const Vans::VansTimelineId& sectionId, std::size_t channelIndex, Vans::VansTimelineTick globalTick)
{
	const Vans::VansTimelineTrack* track = nullptr;
	for (const auto& candidate : m_Edit.Asset().tracks) if (candidate.id == trackId) { track = &candidate; break; }
	if (!track || track->locked) return;
	const Vans::VansTimelineSection* section = nullptr;
	for (auto& candidate : track->sections) if (candidate.id == sectionId) { section = &candidate; break; }
	if (!section || section->locked || channelIndex >= section->channels.size()) return;
	const Vans::VansTimelineChannel& channel = section->channels[channelIndex];
	const auto mapped = MapSectionTick(*section, globalTick);
	if (!mapped.active) return;
	const auto localTick = mapped.localTick;
	const auto existing = std::find_if(channel.keys.begin(), channel.keys.end(),
		[&](const auto& key) { return key.tick == localTick; });
	if (existing != channel.keys.end())
	{
		m_Selection = { SelectionKind::Key, existing->id, trackId, sectionId, channelIndex };
		return;
	}
	Vans::VansTimelineKey key;
	key.tick = localTick;
	key.value = DefaultValue(channel.type);
	if (!channel.keys.empty())
	{
		const auto next = std::lower_bound(channel.keys.begin(), channel.keys.end(), localTick,
			[](const auto& item, auto tick) { return item.tick < tick; });
		key.value = next == channel.keys.begin() ? next->value : std::prev(next)->value;
	}
	const auto result = m_Edit.AddKey(trackId, sectionId, channelIndex, std::move(key));
	if (ApplyEditResult(result)) m_Selection = { SelectionKind::Key, result.objectId, trackId, sectionId, channelIndex };
}

void VansTimelineEditorWindow::AddKeyAtPlayhead()
{
	if (m_Selection.kind != SelectionKind::Channel && m_Selection.kind != SelectionKind::Key) return;
	AddKey(m_Selection.trackId, m_Selection.sectionId, m_Selection.channelIndex, m_Playhead);
}

void VansTimelineEditorWindow::DrawOutliner()
{
	const float scale=VansEditorTheme::ContentScale();
	const VansEditorWidgets::VansPanelIdentity markerIdentity;
	if (ImGui::Selectable("Timeline", m_Selection.kind == SelectionKind::Asset,0,ImVec2(0,m_RowHeight))) m_Selection = {};
	const auto rows = BuildRows();
	const float markerHeight=MarkerPanelHeight(m_Edit.Asset().markers.size());
	if (ImGui::BeginChild("Timeline.Outliner.Rows", ImVec2(0, -markerHeight), true))
	{
		// 两列共用行高；原生 item 额外间距会造成每行累积错位。
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(ImGui::GetStyle().ItemSpacing.x,0));
		const float rowWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x);
		std::optional<std::pair<Vans::VansTimelineId, bool>> pendingLock;
		std::optional<Selection> pendingAdd;
		std::optional<std::pair<Vans::VansTimelineId, Vans::VansTimelineId>> pendingTrackMove;
		for (std::size_t rowIndex = 0; rowIndex < rows.size(); ++rowIndex)
		{
			const TimelineRow& row = rows[rowIndex];
			const auto& track = m_Edit.Asset().tracks[row.trackIndex];
			Vans::VansTimelineId rowId = track.id;
			if (row.kind == TimelineRowKind::Section) rowId = track.sections[row.sectionIndex].id;
			if (row.kind == TimelineRowKind::Channel) rowId = track.sections[row.sectionIndex].channels[row.channelIndex].id;
			const bool selected = row.kind == TimelineRowKind::Track
				? m_Selection.kind == SelectionKind::Track && m_Selection.id == rowId
				: row.kind == TimelineRowKind::Section
				? m_Selection.kind == SelectionKind::Section && m_Selection.id == rowId
				: (m_Selection.kind == SelectionKind::Channel || m_Selection.kind == SelectionKind::Key) &&
				m_Selection.sectionId == track.sections[row.sectionIndex].id &&
				m_Selection.channelIndex == row.channelIndex;
			const ImVec2 position = ImGui::GetCursorScreenPos();
			const float actionWidth=m_RowHeight;
			const float addStart=position.x+rowWidth-actionWidth;
			const float lockStart=addStart-actionWidth;
			const float textY=position.y+(m_RowHeight-ImGui::GetTextLineHeight())*.5f;
			ImGui::PushID(rowId.c_str());
			ImGui::InvisibleButton("##TimelineRow", ImVec2(rowWidth, m_RowHeight));
			const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
			const bool hovered = ImGui::IsItemHovered();
			ImDrawList* draw = ImGui::GetWindowDrawList();
			if (selected) draw->AddRectFilled(position, ImVec2(position.x + rowWidth, position.y + m_RowHeight),
				VansEditorTheme::ColorU32(VansEditorColor::AccentSoft, 0.7f));
			draw->AddLine(ImVec2(position.x, position.y + m_RowHeight),
				ImVec2(position.x + rowWidth, position.y + m_RowHeight), VansEditorTheme::ColorU32(VansEditorColor::Line, 0.8f));
			const float textX = position.x + (row.kind == TimelineRowKind::Channel ? 48.0f : 30.0f)*scale;
			if (row.kind == TimelineRowKind::Track)
			{
				const bool collapsed = m_CollapsedTracks.find(track.id) != m_CollapsedTracks.end();
				const float centerY=position.y+m_RowHeight*.5f;
				const ImVec2 triangle[3] = {
					ImVec2(position.x+8*scale,centerY-4*scale),
					collapsed?ImVec2(position.x+8*scale,centerY+4*scale):ImVec2(position.x+16*scale,centerY-4*scale),
					collapsed?ImVec2(position.x+15*scale,centerY):ImVec2(position.x+12*scale,centerY+4*scale)};
				draw->AddTriangleFilled(triangle[0], triangle[1], triangle[2], VansEditorTheme::ColorU32(VansEditorColor::Secondary));
				draw->AddRectFilled(ImVec2(position.x + 21*scale, position.y + 6*scale),
					ImVec2(position.x + 24*scale, position.y + m_RowHeight - 6*scale), TrackColor(track, selected));
			}
			const std::string& label = row.kind == TimelineRowKind::Track ?
				(track.name.empty() ? track.type.stableName : track.name) :
				row.kind == TimelineRowKind::Section ? track.sections[row.sectionIndex].name :
				track.sections[row.sectionIndex].channels[row.channelIndex].name;
			draw->PushClipRect(ImVec2(textX,position.y),
				ImVec2(std::max(textX,(row.kind==TimelineRowKind::Track?lockStart:addStart)-2*scale),position.y+m_RowHeight),true);
			draw->AddText(ImVec2(textX, textY), row.kind == TimelineRowKind::Channel
				? VansEditorTheme::ColorU32(VansEditorColor::Muted) : VansEditorTheme::ColorU32(VansEditorColor::Text), label.c_str());
			draw->PopClipRect();
			if (row.kind == TimelineRowKind::Track)
			{
				const auto* descriptor = Vans::VansTimelineTrackDescriptorRegistry::Find(m_TrackDescriptors, track.type);
				const bool canAddSection = descriptor && descriptor->supportsSections && !track.locked;
				DrawEditorIcon(track.locked?VansEditorIcon::Lock:VansEditorIcon::Unlock,
					ImVec2(lockStart+(actionWidth-ImGui::GetTextLineHeight())*.5f,textY),ImGui::GetTextLineHeight());
				if (canAddSection)
					draw->AddText(ImVec2(addStart+(actionWidth-ImGui::CalcTextSize("+").x)*.5f,textY),
						VansEditorTheme::ColorU32(VansEditorColor::Secondary), "+");
				if (clicked)
				{
					const float localX = ImGui::GetIO().MousePos.x - position.x;
					if (localX < 23.0f*scale)
					{
						if (m_CollapsedTracks.erase(track.id) == 0) m_CollapsedTracks.insert(track.id);
					}
					else if (localX >= rowWidth-actionWidth*2 && localX < rowWidth-actionWidth)
						pendingLock = std::make_pair(track.id, !track.locked);
					else if (localX >= rowWidth-actionWidth && canAddSection)
						pendingAdd = Selection{ SelectionKind::Track, track.id };
					else m_Selection = { SelectionKind::Track, track.id };
				}
			}
			else if (clicked)
			{
				if (row.kind == TimelineRowKind::Section)
					m_Selection = { SelectionKind::Section, rowId, track.id };
				else
				{
					m_Selection = { SelectionKind::Channel, rowId, track.id,
						track.sections[row.sectionIndex].id, row.channelIndex };
				}
			}
			if (row.kind == TimelineRowKind::Channel && !track.locked && !track.sections[row.sectionIndex].locked)
			{
				draw->AddText(ImVec2(addStart+(actionWidth-ImGui::CalcTextSize("+").x)*.5f,textY),
					VansEditorTheme::ColorU32(VansEditorColor::Secondary), "+");
				if (clicked && ImGui::GetIO().MousePos.x - position.x >= rowWidth-actionWidth)
					pendingAdd = m_Selection;
			}
			if (hovered && ImGui::BeginDragDropTarget())
			{
				if (row.kind == TimelineRowKind::Track)
					if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("Timeline.Track"))
					{
						const std::string source(static_cast<const char*>(payload->Data));
						if (source != track.id)
							pendingTrackMove = std::make_pair(source, track.id);
					}
				ImGui::EndDragDropTarget();
			}
			if (row.kind == TimelineRowKind::Track && ImGui::BeginDragDropSource())
			{
				ImGui::SetDragDropPayload("Timeline.Track", track.id.c_str(), track.id.size() + 1);
				ImGui::TextUnformatted(label.c_str());
				ImGui::EndDragDropSource();
			}
			ImGui::PopID();
		}
		ImGui::PopStyleVar();
		SynchronizeVerticalScroll(m_OutlinerAppliedScroll);
		ImGui::EndChild();
		if (pendingLock)
		{
			const auto result = m_Edit.SetTrackLocked(pendingLock->first, pendingLock->second);
			ApplyEditResult(result);
		}
		if (pendingTrackMove)
			ApplyEditResult(m_Edit.MoveTrack(pendingTrackMove->first, {}, pendingTrackMove->second));
		if (pendingAdd)
		{
			if (pendingAdd->kind == SelectionKind::Track) AddSectionAtPlayhead(pendingAdd->id);
			else AddKey(pendingAdd->trackId, pendingAdd->sectionId, pendingAdd->channelIndex, m_Playhead);
		}
	}
	else ImGui::EndChild();
	if (!m_Edit.Asset().markers.empty())
	{
		ImGui::BeginChild("Timeline.Markers",ImVec2(0,0),true);
		{
			VansEditorWidgets::VansPanelIdentityScope identity(markerIdentity);
			if (ImGui::TreeNode("Markers"))
			{
				for (const auto& marker : m_Edit.Asset().markers)
				{
					ImGui::PushID(marker.id.c_str());
					if (ImGui::Selectable(marker.label.empty() ? marker.id.c_str() : marker.label.c_str(),
						m_Selection.kind == SelectionKind::Marker && m_Selection.id == marker.id))
						m_Selection = { SelectionKind::Marker, marker.id };
					ImGui::PopID();
				}
				ImGui::TreePop();
			}
		}
		ImGui::EndChild();
	}
}

void VansTimelineEditorWindow::HandleCanvasDrag()
{
	if (m_CanvasDrag.kind == CanvasDragKind::None || m_Edit.HasConflict()) return;
	if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
	{
		const auto delta = static_cast<Vans::VansTimelineTick>(std::llround(
			(ImGui::GetIO().MousePos.x - m_CanvasDrag.initialMouseX) / std::max(0.0002, m_PixelsPerTick)));
		Vans::TimelineEditResult result{ true, {}, {} };
		if (m_CanvasDrag.kind == CanvasDragKind::MoveSection)
			result = m_Edit.MoveSection(m_CanvasDrag.trackId, m_CanvasDrag.sectionId,
				SnapTick(m_CanvasDrag.initialStartTick + delta));
		else if (m_CanvasDrag.kind == CanvasDragKind::TrimSectionStart)
		{
			const auto end = m_CanvasDrag.initialStartTick + m_CanvasDrag.initialDurationTicks;
			const auto start = std::min(SnapTick(m_CanvasDrag.initialStartTick + delta), end - 1);
			result = m_Edit.TrimSection(m_CanvasDrag.trackId, m_CanvasDrag.sectionId, start, end - start);
		}
		else if (m_CanvasDrag.kind == CanvasDragKind::TrimSectionEnd)
		{
			const auto end = std::max(SnapTick(m_CanvasDrag.initialStartTick +
				m_CanvasDrag.initialDurationTicks + delta), m_CanvasDrag.initialStartTick + 1);
			result = m_Edit.TrimSection(m_CanvasDrag.trackId, m_CanvasDrag.sectionId,
				m_CanvasDrag.initialStartTick, end - m_CanvasDrag.initialStartTick);
		}
		else if (m_CanvasDrag.kind == CanvasDragKind::MoveKey)
		{
			const auto* section = FindSection(m_Edit.Asset());
			if (!section || section->id != m_CanvasDrag.sectionId) return;
			const auto global = SnapTick(m_CanvasDrag.initialStartTick + m_CanvasDrag.initialLocalTick + delta);
			const auto mapped = MapSectionTick(*section, global);
			if (!mapped.active) return;
			result = m_Edit.MoveKey(m_CanvasDrag.trackId, m_CanvasDrag.sectionId,
				m_CanvasDrag.channelIndex, m_CanvasDrag.objectId,
				delta == 0 ? m_CanvasDrag.initialKeyTick : mapped.localTick);
		}
		else if (m_CanvasDrag.kind == CanvasDragKind::MoveMarker)
			result = m_Edit.MoveMarker(m_CanvasDrag.objectId, SnapTick(m_CanvasDrag.initialLocalTick + delta));
		if (!result)
		{
			SetError(result.message);
			m_Edit.CancelInteraction();
			m_CanvasDrag = {};
		}
		else RefreshPreview();
	}
	else
	{
		const auto result = m_Edit.CommitInteraction();
		if (!ApplyEditResult(result) && !result.conflict)
		{
			m_Edit.CancelInteraction();
			RefreshPreview();
		}
		m_CanvasDrag = {};
	}
}

void VansTimelineEditorWindow::DrawTimeline()
{
	HandleCanvasDrag();
	const auto rows = BuildRows();
	const ImVec2 rulerPosition = ImGui::GetCursorScreenPos();
	const ImVec2 rulerSize(std::max(1.0f, ImGui::GetContentRegionAvail().x), m_RowHeight);
	m_LastCanvasWidth = rulerSize.x;
	ImGui::InvisibleButton("Timeline.Ruler", rulerSize);
	const bool rulerHovered = ImGui::IsItemHovered();
	ImDrawList* draw = ImGui::GetWindowDrawList();
	draw->AddRectFilled(rulerPosition, ImVec2(rulerPosition.x + rulerSize.x, rulerPosition.y + rulerSize.y), VansEditorTheme::ColorU32(VansEditorColor::Surface2));
	const auto frameTicks = std::max<Vans::VansTimelineTick>(1,
		Vans::VansTimelineTime::FrameToTick(1, m_Edit.Asset().timebase));
	Vans::VansTimelineTick gridStep = frameTicks;
	while (gridStep * m_PixelsPerTick < 58.0) gridStep *= 5;
	const auto firstGrid = static_cast<Vans::VansTimelineTick>(std::floor(
		static_cast<double>(m_ViewStart) / gridStep) * gridStep);
	for (Vans::VansTimelineTick tick = firstGrid; tick <= m_Edit.Asset().durationTicks + gridStep; tick += gridStep)
	{
		const float x = static_cast<float>(TickToX(tick, rulerPosition.x));
		if (x < rulerPosition.x - 1.0f || x > rulerPosition.x + rulerSize.x + 1.0f) continue;
		draw->AddLine(ImVec2(x, rulerPosition.y), ImVec2(x, rulerPosition.y + rulerSize.y), VansEditorTheme::ColorU32(VansEditorColor::ControlBorder, 0.56f));
		draw->AddText(ImVec2(x + 4.0f, rulerPosition.y + 6.0f), VansEditorTheme::ColorU32(VansEditorColor::Secondary), FormatTick(tick).c_str());
	}
	const float rulerPlayheadX = static_cast<float>(TickToX(m_Playhead, rulerPosition.x));
	draw->AddLine(ImVec2(rulerPlayheadX, rulerPosition.y), ImVec2(rulerPlayheadX, rulerPosition.y + rulerSize.y), VansEditorTheme::ColorU32(VansEditorColor::Error), 2.0f);
	if (rulerHovered)
	{
		if (ImGui::GetIO().KeyCtrl && ImGui::GetIO().MouseWheel != 0.0f)
		{
			const auto anchor = XToTick(ImGui::GetIO().MousePos.x, rulerPosition.x);
			m_PixelsPerTick = std::clamp(m_PixelsPerTick * (ImGui::GetIO().MouseWheel > 0.0f ? 1.20 : 0.80), 0.0002, 8.0);
			m_ViewStart = anchor - static_cast<Vans::VansTimelineTick>((ImGui::GetIO().MousePos.x - rulerPosition.x) / m_PixelsPerTick);
		}
		if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
		{
			bool markerHit = false;
			for (const auto& marker : m_Edit.Asset().markers)
			{
				const float x = static_cast<float>(TickToX(marker.tick, rulerPosition.x));
				if (std::abs(ImGui::GetIO().MousePos.x - x) > 7.0f) continue;
				markerHit = true;
				if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
				{
					m_Selection = { SelectionKind::Marker, marker.id };
					if (m_Edit.BeginInteraction()) m_CanvasDrag = { CanvasDragKind::MoveMarker, {}, {}, marker.id, 0, 0, 0, marker.tick, ImGui::GetIO().MousePos.x };
				}
				break;
			}
			if (!markerHit) SeekPreview(SnapTick(XToTick(ImGui::GetIO().MousePos.x, rulerPosition.x)));
		}
		if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle) || ImGui::IsMouseDragging(ImGuiMouseButton_Right))
			m_ViewStart -= static_cast<Vans::VansTimelineTick>(ImGui::GetIO().MouseDelta.x / m_PixelsPerTick);
	}
	const float markerHeight=MarkerPanelHeight(m_Edit.Asset().markers.size());
	if (ImGui::BeginChild("Timeline.Canvas.Rows", ImVec2(0, -markerHeight), true, ImGuiWindowFlags_HorizontalScrollbar))
	{
		const ImVec2 canvasPosition = ImGui::GetCursorScreenPos();
		const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
		const float totalHeight = std::max(canvasSize.y, m_RowHeight * static_cast<float>(rows.size()) + 6.0f);
		ImGui::InvisibleButton("Timeline.Canvas.Interaction", ImVec2(std::max(1.0f, canvasSize.x), totalHeight));
		const bool hovered = ImGui::IsItemHovered();
		draw = ImGui::GetWindowDrawList();
		const ImVec2 clipMin = ImGui::GetWindowPos();
		const ImVec2 clipMax = ImVec2(clipMin.x + ImGui::GetWindowWidth(), clipMin.y + ImGui::GetWindowHeight());
		draw->PushClipRect(clipMin, clipMax, true);
		const auto rangeX = [&](Vans::VansTimelineTick tick)
		{ return static_cast<float>(TickToX(tick, canvasPosition.x)); };
		const float workStartX = rangeX(m_Edit.Asset().workRange.startTick);
		const float workEndX = rangeX(m_Edit.Asset().workRange.endTick);
		if (workEndX > workStartX) draw->AddRectFilled(ImVec2(workStartX, clipMin.y), ImVec2(workEndX, clipMax.y), VansEditorTheme::ColorU32(VansEditorColor::Surface1, 0.47f));
		for (Vans::VansTimelineTick tick = firstGrid; tick <= m_Edit.Asset().durationTicks + gridStep; tick += gridStep)
		{
			const float x = rangeX(tick);
			if (x >= clipMin.x && x <= clipMax.x) draw->AddLine(ImVec2(x, clipMin.y), ImVec2(x, clipMax.y), VansEditorTheme::ColorU32(VansEditorColor::Line, 0.45f));
		}
		bool canvasObjectClicked = false;
		std::optional<std::tuple<std::string, std::string, std::size_t, Vans::VansTimelineTick>> pendingKey;
		for (std::size_t rowIndex = 0; rowIndex < rows.size(); ++rowIndex)
		{
			const TimelineRow& row = rows[rowIndex];
			const auto& track = m_Edit.Asset().tracks[row.trackIndex];
			const float y = canvasPosition.y + static_cast<float>(rowIndex) * m_RowHeight;
			if (y + m_RowHeight < clipMin.y || y > clipMax.y) continue;
			const bool selectedTrack = m_Selection.kind == SelectionKind::Track && m_Selection.id == track.id;
			if (row.kind == TimelineRowKind::Track)
			{
				draw->AddRectFilled(ImVec2(clipMin.x, y), ImVec2(clipMax.x, y + m_RowHeight), VansEditorTheme::ColorU32(VansEditorColor::Surface1, 0.86f));
				for (const auto& section : track.sections)
				{
					const float x0 = rangeX(section.startTick), x1 = rangeX(section.startTick + section.durationTicks);
					const bool selected = m_Selection.kind == SelectionKind::Section && m_Selection.id == section.id;
					const ImVec2 minimum(std::max(clipMin.x, x0), y + 4.0f), maximum(std::min(clipMax.x, x1), y + m_RowHeight - 4.0f);
					if (maximum.x <= minimum.x) continue;
					draw->AddRectFilled(minimum, maximum, TrackColor(track, selected || selectedTrack, track.locked), ImGui::GetStyle().FrameRounding);
					draw->AddRect(minimum, maximum, selected ? VansEditorTheme::ColorU32(VansEditorColor::Warning) : VansEditorTheme::ColorU32(VansEditorColor::ControlBorder), ImGui::GetStyle().FrameRounding, 0, selected ? 2.0f : 1.0f);
					draw->PushClipRect(minimum, maximum, true);
					draw->AddText(ImVec2(minimum.x + 6.0f, minimum.y + 4.0f), VansEditorTheme::ColorU32(VansEditorColor::Text), section.name.c_str());
					draw->PopClipRect();
					if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
						ImGui::GetIO().MousePos.x >= minimum.x && ImGui::GetIO().MousePos.x <= maximum.x &&
						ImGui::GetIO().MousePos.y >= minimum.y && ImGui::GetIO().MousePos.y <= maximum.y)
					{
						m_Selection = { SelectionKind::Section, section.id, track.id };
						canvasObjectClicked = true;
					}
				}
			}
			else if (row.kind == TimelineRowKind::Section)
			{
				const auto& section = track.sections[row.sectionIndex];
				const float x0 = rangeX(section.startTick), x1 = rangeX(section.startTick + section.durationTicks);
				const bool selected = m_Selection.kind == SelectionKind::Section && m_Selection.id == section.id;
				draw->AddRectFilled(ImVec2(clipMin.x, y), ImVec2(clipMax.x, y + m_RowHeight), VansEditorTheme::ColorU32(VansEditorColor::Surface1, 0.86f));
				const ImVec2 minimum(std::max(clipMin.x, x0), y + 3.0f), maximum(std::min(clipMax.x, x1), y + m_RowHeight - 3.0f);
				if (maximum.x > minimum.x)
				{
					draw->AddRectFilled(minimum, maximum, TrackColor(track, selected, track.locked), ImGui::GetStyle().FrameRounding);
					draw->AddRect(minimum, maximum, selected ? VansEditorTheme::ColorU32(VansEditorColor::Warning) : VansEditorTheme::ColorU32(VansEditorColor::ControlBorder), ImGui::GetStyle().FrameRounding, 0, selected ? 2.0f : 1.0f);
					draw->AddText(ImVec2(minimum.x + 6.0f, minimum.y + 4.0f), VansEditorTheme::ColorU32(VansEditorColor::Text), section.name.c_str());
					if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
						ImGui::GetIO().MousePos.x >= minimum.x && ImGui::GetIO().MousePos.x <= maximum.x &&
						ImGui::GetIO().MousePos.y >= minimum.y && ImGui::GetIO().MousePos.y <= maximum.y)
					{
						m_Selection = { SelectionKind::Section, section.id, track.id };
						canvasObjectClicked = true;
						if (!track.locked && !section.locked && m_Edit.BeginInteraction())
						{
							CanvasDragKind kind = CanvasDragKind::MoveSection;
							if (std::abs(ImGui::GetIO().MousePos.x - x0) <= 7.0f) kind = CanvasDragKind::TrimSectionStart;
							else if (std::abs(ImGui::GetIO().MousePos.x - x1) <= 7.0f) kind = CanvasDragKind::TrimSectionEnd;
							m_CanvasDrag = { kind, track.id, section.id, {}, 0, section.startTick,
								section.durationTicks, 0, ImGui::GetIO().MousePos.x };
						}
					}
				}
			}
			else
			{
				const auto& section = track.sections[row.sectionIndex];
				const auto& channel = section.channels[row.channelIndex];
				const float x0 = rangeX(section.startTick), x1 = rangeX(section.startTick + section.durationTicks);
				const bool selected = (m_Selection.kind == SelectionKind::Channel || m_Selection.kind == SelectionKind::Key) &&
					m_Selection.sectionId == section.id && m_Selection.channelIndex == row.channelIndex;
				draw->AddRectFilled(ImVec2(clipMin.x, y), ImVec2(clipMax.x, y + m_RowHeight), VansEditorTheme::ColorU32(VansEditorColor::Surface3, 0.73f));
				draw->AddLine(ImVec2(std::max(clipMin.x, x0), y + m_RowHeight * 0.5f),
					ImVec2(std::min(clipMax.x, x1), y + m_RowHeight * 0.5f), ChannelColor(track, selected), 2.0f);
				VisitProjectedKeys(section, channel, XToTick(clipMin.x - 8.0f, canvasPosition.x),
					XToTick(clipMax.x + 8.0f, canvasPosition.x), m_PixelsPerTick, [&](const auto& key, VansTimelineTick tick)
				{
					const float keyX = rangeX(tick);
					const bool keySelected = m_Selection.kind == SelectionKind::Key && m_Selection.id == key.id;
					const ImVec2 center(keyX, y + m_RowHeight * 0.5f);
					const ImVec2 diamond[4] = { ImVec2(center.x, center.y - 6.0f), ImVec2(center.x + 6.0f, center.y),
						ImVec2(center.x, center.y + 6.0f), ImVec2(center.x - 6.0f, center.y) };
					draw->AddQuadFilled(diamond[0], diamond[1], diamond[2], diamond[3],
						keySelected ? VansEditorTheme::ColorU32(VansEditorColor::Warning) : VansEditorTheme::ColorU32(VansEditorColor::Text));
					if (hovered && !canvasObjectClicked && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
						std::abs(ImGui::GetIO().MousePos.x - keyX) <= 8.0f &&
						std::abs(ImGui::GetIO().MousePos.y - center.y) <= 8.0f)
					{
						m_Selection = { SelectionKind::Key, key.id, track.id, section.id, row.channelIndex };
						canvasObjectClicked = true;
						if (!track.locked && !section.locked && m_Edit.BeginInteraction())
							m_CanvasDrag = { CanvasDragKind::MoveKey, track.id, section.id, key.id, row.channelIndex,
								section.startTick, section.durationTicks, tick - section.startTick,
								ImGui::GetIO().MousePos.x, key.tick };
					}
				});
				if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !canvasObjectClicked &&
					ImGui::GetIO().MousePos.y >= y && ImGui::GetIO().MousePos.y <= y + m_RowHeight)
				{
					m_Selection = { SelectionKind::Channel, channel.id, track.id, section.id, row.channelIndex };
					const auto globalTick = SnapTick(XToTick(ImGui::GetIO().MousePos.x, canvasPosition.x));
					if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && globalTick >= section.startTick &&
						globalTick < section.startTick + section.durationTicks)
						pendingKey = std::make_tuple(track.id, section.id, row.channelIndex, globalTick);
					else SeekPreview(globalTick);
				}
			}
		}
		for (const auto& marker : m_Edit.Asset().markers)
		{
			const float x = rangeX(marker.tick);
			if (x < clipMin.x - 8.0f || x > clipMax.x + 8.0f) continue;
			draw->AddLine(ImVec2(x, clipMin.y), ImVec2(x, clipMax.y),
				marker.id == m_Selection.id ? VansEditorTheme::ColorU32(VansEditorColor::Warning) : VansEditorTheme::ColorU32(VansEditorColor::Warning, 0.82f), 1.5f);
		}
		const float playheadX = rangeX(m_Playhead);
		draw->AddLine(ImVec2(playheadX, clipMin.y), ImVec2(playheadX, clipMax.y), VansEditorTheme::ColorU32(VansEditorColor::Error), 2.0f);
		draw->PopClipRect();
		if (hovered && ImGui::GetIO().KeyShift && ImGui::GetIO().MouseWheel != 0.0f)
			m_ViewStart -= static_cast<Vans::VansTimelineTick>(ImGui::GetIO().MouseWheel * 96.0 / m_PixelsPerTick);
		SynchronizeVerticalScroll(m_CanvasAppliedScroll);
		ImGui::EndChild();
		if (pendingKey) AddKey(std::get<0>(*pendingKey), std::get<1>(*pendingKey), std::get<2>(*pendingKey), std::get<3>(*pendingKey));
	}
	else ImGui::EndChild();
}

bool VansTimelineEditorWindow::DrawSerializedValue(const char* label, Vans::VansSerializedValue& value, bool readOnly)
{
	bool changed = false;
	ImGui::BeginDisabled(readOnly);
	switch (value.kind)
	{
	case Vans::VansSerializedValue::Kind::Null: ImGui::TextDisabled("%s: null", label); break;
	case Vans::VansSerializedValue::Kind::Bool:
		changed = VansEditorWidgets::PropertyRow(label, [&] { return ImGui::Checkbox(label, &value.boolValue); }); break;
	case Vans::VansSerializedValue::Kind::Int:
		changed = VansEditorWidgets::PropertyRow(label, [&] { return ImGui::InputScalar(label, ImGuiDataType_S64, &value.intValue); }); break;
	case Vans::VansSerializedValue::Kind::Float:
		changed = VansEditorWidgets::PropertyRow(label, [&] { return ImGui::InputDouble(label, &value.floatValue); }); break;
	case Vans::VansSerializedValue::Kind::String:
		changed = DrawTextProperty(label, label, value.stringValue); break;
	case Vans::VansSerializedValue::Kind::Array:
		if (ImGui::TreeNode(label))
		{
			for (std::size_t index = 0; index < value.arrayItems.size(); ++index)
			{
				ImGui::PushID(static_cast<int>(index));
				changed = DrawSerializedValue("value", value.arrayItems[index], readOnly) || changed;
				ImGui::PopID();
			}
			ImGui::TreePop();
		}
		break;
	case Vans::VansSerializedValue::Kind::Object:
		if (ImGui::TreeNode(label))
		{
			for (auto& [name, field] : value.objectFields)
			{
				ImGui::PushID(name.c_str());
				changed = DrawSerializedValue(name.c_str(), field, readOnly) || changed;
				ImGui::PopID();
			}
			ImGui::TreePop();
		}
		break;
	}
	ImGui::EndDisabled();
	return changed;
}

bool VansTimelineEditorWindow::DrawStructuredValue(const char* label, Vans::VansSerializedValue& value,
	const Vans::EditorAPI::TimelinePayloadSchemaInfo* schema)
{
	using Json = Vans::VansTimelineSerialization::Json;
	const auto* viewport = ImGui::GetWindowViewport();
	if (VansEditorWidgets::PropertyRow(label, [&] { return ImGui::Button(u8"编辑…###Edit structured value"); }))
	{
		m_StructuredValueDraft = Vans::EncodeSerializedValueJson<Json>(value).dump(2);
		m_StructuredValueError.clear();
		ImGui::OpenPopup("Timeline structured value");
		ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	}
	bool changed = false;
	if (ImGui::BeginPopup("Timeline structured value"))
	{
		const float scale = VansEditorTheme::ContentScale();
		ImGui::TextUnformatted(label);
		if (schema && ImGui::TreeNode(u8"载荷字段"))
		{
			for (const auto& field : schema->fields)
				ImGui::TextWrapped("%s  %s%s", field.name.c_str(), field.type.c_str(), field.required ? u8"（必填）" : "");
			ImGui::TreePop();
		}
		const auto workSize = viewport->WorkSize;
		ImGui::InputTextMultiline("##draft", &m_StructuredValueDraft,
			ImVec2(std::min(260.0f * scale, workSize.x * 0.7f), std::min(120.0f * scale, workSize.y * 0.45f)));
		if (m_StructuredValueError.empty()) ImGui::Spacing();
		else ImGui::TextUnformatted(m_StructuredValueError.c_str());
		if (VansEditorWidgets::HistoryButton("Apply structured value", u8"应用"))
		{
			const auto parsed = Json::parse(m_StructuredValueDraft, nullptr, false);
			if (parsed.is_discarded()) m_StructuredValueError = u8"JSON 格式无效";
			else
			{
				auto candidate = Vans::DecodeSerializedValueJson(parsed);
				if (!schema || m_ActiveAPI->ValidateTimelinePayload(schema->typeId, candidate, m_StructuredValueError))
				{
					value = std::move(candidate);
					changed = true;
					ImGui::CloseCurrentPopup();
				}
			}
		}
		ImGui::SameLine();
		if (VansEditorWidgets::HistoryButton("Cancel structured value", u8"取消")) ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}
	return changed;
}

bool VansTimelineEditorWindow::DrawExtensionFields(const Vans::VansTimelineSourceSchema& schema,
	Vans::VansSerializedValue& data, const Vans::VansSerializedValue* inherited)
{
	if (schema.fields.empty() && data.objectFields.empty()) return false;
	if (!ImGui::TreeNode(u8"轨道参数###Extension data")) return false;
	bool changed = false;
	for (const auto& field : schema.fields)
	{
		ImGui::PushID(field.name.c_str());
		const auto* authored = Vans::VansTimelineFindSourceField(data, field.name);
		const bool canInherit = inherited && authored;
		const auto* effective = authored ? authored :
			(inherited ? Vans::VansTimelineFindSourceField(*inherited, field.name) : nullptr);
		auto value = effective ? *effective : Vans::VansTimelineEncodeSourceValue(field.defaultValue);
		bool fieldChanged = false;
		if (!field.enumValues.empty())
			fieldChanged = DrawEnumProperty(field.name.c_str(), "Value", field.enumValues, value.stringValue);
		else if (field.type == Vans::VansTimelineValueType::Struct)
			fieldChanged = DrawStructuredValue(field.name.c_str(), value);
		else if (value.kind == Vans::VansSerializedValue::Kind::String)
			fieldChanged = VansEditorWidgets::PropertyRow(field.name.c_str(), [&]
			{
				return ImGui::InputText("Value", &value.stringValue, ImGuiInputTextFlags_EnterReturnsTrue);
			});
		else
			fieldChanged = DrawSerializedValue(field.name.c_str(), value);

		if (fieldChanged)
		{
			Vans::SetSerializedObjectField(data, field.name, std::move(value));
			changed = true;
		}
		if (canInherit && VansEditorWidgets::HistoryButton("Inherit field", u8"恢复轨道值"))
			changed |= Vans::EraseSerializedObjectField(data, field.name);
		ImGui::PopID();
	}
	for (auto& [name, field] : data.objectFields)
	{
		if (std::any_of(schema.fields.begin(), schema.fields.end(),
			[&](const auto& entry) { return entry.name == name; })) continue;
		ImGui::PushID(name.c_str());
		changed |= DrawSerializedValue(name.c_str(), field, !schema.allowAdditionalFields);
		ImGui::PopID();
	}
	ImGui::TreePop();
	return changed;
}

bool VansTimelineEditorWindow::DrawMarkerEvent(Vans::VansTimelineMarker& marker)
{
	const auto schemas = m_ActiveAPI->GetTimelinePayloadSchemas();
	auto selected = std::find_if(schemas.begin(), schemas.end(),
		[&](const auto& schema) { return schema.typeId == marker.payloadType.value; });
	const char* caption = selected != schemas.end() ? selected->stableName.c_str()
		: (marker.payloadType ? u8"当前 Schema 未注册" : u8"无");
	bool changed = false;
	if (VansEditorWidgets::VansPropertyCombo combo("Marker Payload Schema", caption, 0, u8"载荷 Schema"); combo)
	{
		if (ImGui::Selectable(u8"无", !marker.payloadType) && marker.payloadType)
		{
			marker.payloadType = {};
			marker.runtimeObservable = false;
			changed = true;
			selected = schemas.end();
		}
		for (auto candidate = schemas.begin(); candidate != schemas.end(); ++candidate)
		{
			const bool active = candidate == selected;
			if (ImGui::Selectable(candidate->stableName.c_str(), active) && !active)
			{
				std::string error;
				if (!marker.runtimeObservable ||
					m_ActiveAPI->ValidateTimelinePayload(candidate->typeId, marker.payload, error))
				{
					marker.payloadType.value = candidate->typeId;
					selected = candidate;
					changed = true;
				}
				else SetError(std::move(error));
			}
			if (active) ImGui::SetItemDefaultFocus();
		}
		if (schemas.empty()) ImGui::TextDisabled(u8"当前场景没有注册载荷 Schema");
	}
	if (selected != schemas.end()) changed |= DrawStructuredValue(u8"载荷", marker.payload, &*selected);
	auto observable = marker.runtimeObservable;
	ImGui::BeginDisabled(selected == schemas.end() && !observable);
	const bool setObservable = VansEditorWidgets::BooleanProperty("Runtime observable", u8"运行时可观察", &observable);
	ImGui::EndDisabled();
	if (setObservable)
	{
		std::string error;
		if (!observable || m_ActiveAPI->ValidateTimelinePayload(marker.payloadType.value, marker.payload, error))
		{
			marker.runtimeObservable = observable;
			changed = true;
		}
		else SetError(std::move(error));
	}
	changed |= DrawEnumProperty(u8"触发策略", "Marker Fire Policy", Vans::VansTimelineEventFirePolicies(), marker.firePolicy);
	changed |= VansEditorWidgets::BooleanProperty("Editor safe", u8"编辑器安全事件", &marker.editorSafe);
	return changed;
}

bool VansTimelineEditorWindow::DrawSectionCommands(
	const Vans::VansTimelineTrack& track, const Vans::VansTimelineSection& section)
{
	const bool editable = !track.locked && !section.locked;
	ImGui::BeginDisabled(!editable);
	if (VansEditorWidgets::HistoryButton("Section edit commands", u8"片段编辑"))
		ImGui::OpenPopup("Timeline section commands");
	ImGui::EndDisabled();
	if (!ImGui::BeginPopup("Timeline section commands")) return false;

	const auto moveStart = std::clamp(m_Playhead, Vans::VansTimelineTick{0},
		m_Edit.Asset().durationTicks - section.durationTicks);
	const auto duration = m_Playhead - section.startTick;
	const auto* descriptor = Vans::VansTimelineTrackDescriptorRegistry::Find(m_TrackDescriptors, track.type);
	const bool move = VansEditorWidgets::MenuItem("Ripple move to playhead", u8"移动到播放头并联动后续片段",
		nullptr, false, editable && moveStart != section.startTick);
	const bool trim = VansEditorWidgets::MenuItem("Ripple trim end to playhead", u8"修剪末尾到播放头并联动后续片段",
		nullptr, false, editable && descriptor && !descriptor->pointOnly && duration > 0 && duration != section.durationTicks);
	const bool split = VansEditorWidgets::MenuItem("Split at playhead", u8"在播放头分割",
		nullptr, false, m_Edit.CanSplitSection(track, section, m_Playhead));
	const bool canRetime = m_Edit.CanRetimeSection(track, section);
	const bool scale = VansEditorWidgets::MenuItem("Scale end to playhead", u8"缩放片段至播放头",
		nullptr, false, canRetime && duration > 0 && duration != section.durationTicks);
	const bool extend = VansEditorWidgets::MenuItem("Loop extend to playhead", u8"循环延长至播放头",
		nullptr, false, canRetime && duration > section.durationTicks);
	ImGui::EndPopup();
	if (split)
	{
		const auto trackId = track.id;
		const auto result = m_Edit.SplitSection(trackId, section.id, m_Playhead);
		if (ApplyEditResult(result)) m_Selection = { SelectionKind::Section, result.objectId, trackId };
		return true;
	}
	if (move) ApplyEditResult(m_Edit.RippleMoveSection(track.id, section.id, moveStart));
	else if (trim) ApplyEditResult(m_Edit.RippleTrimSection(track.id, section.id, section.startTick, duration));
	else if (scale) ApplyEditResult(m_Edit.ScaleSection(track.id, section.id, duration));
	else if (extend) ApplyEditResult(m_Edit.LoopExtendSection(track.id, section.id, duration));
	else return false;
	return true;
}

bool VansTimelineEditorWindow::DrawAssetReference(const char* caption, const char* id,
	Vans::EditorAPI::AssetType type, std::string& guid, std::string& path)
{
	const auto& assetAPI = static_cast<const Vans::EditorAPI::IAssetEditorAPI&>(*m_ActiveAPI);
	const Vans::ObjectReferenceSlotDescriptor slot{Vans::EditorObjectDomain::ProjectAsset, type, {},
		Vans::ObjectReferenceStoragePolicy::GuidObject};
	std::string displayGuid = guid;
	if (displayGuid.empty() && !path.empty())
	{
		if (const auto resolved = assetAPI.ResolveAssetPath(path);
			resolved && (type == Vans::EditorAPI::AssetType::Unknown || resolved->type == type))
			displayGuid = resolved->guid;
	}
	if (displayGuid.empty() && !path.empty()) ImGui::TextWrapped("%s", path.c_str());
	auto value = Vans::VansSerializedValue::Object({{"guid", Vans::VansSerializedValue::String(displayGuid)}});
	if (!InspectorControls::DrawSerializedAssetReference(&assetAPI, caption, value, id, slot, m_AssetReferenceSearch))
		return false;
	guid = Vans::ReadObjectReferenceSlotHandle(value, slot).guid;
	path.clear();
	return true;
}

bool VansTimelineEditorWindow::DrawBindingInspector(Vans::VansTimelineBinding& binding)
{
	bool changed = DrawTextProperty(u8"绑定名称", "Binding.Name", binding.displayName);
	changed |= VansEditorWidgets::BooleanProperty("Binding.Required", u8"必需绑定", &binding.required);
	ImGui::TextWrapped(u8"绑定 ID  %s", binding.id.c_str());
	if (!binding.targetGuid.empty())
		ImGui::TextWrapped(u8"实体  %s", binding.targetGuid == "owner" ? u8"实例所属实体" : binding.targetGuid.c_str());
	if (!binding.componentGuid.empty())
		ImGui::TextWrapped(u8"组件  %s  %s", binding.componentType.c_str(), binding.componentGuid.c_str());
	if (!binding.scenePathHint.empty()) ImGui::TextWrapped(u8"场景  %s", binding.scenePathHint.c_str());
	switch (binding.kind)
	{
	case VansTimelineBindingKind::SceneEntity:
	{
		const auto& selected = Vans::VansEditorSelectionService::Get().EntityGuid();
		ImGui::BeginDisabled(selected.empty() || (selected == binding.targetGuid && binding.scenePathHint.empty()));
		const bool rebindSelected = VansEditorWidgets::HistoryButton("Rebind selected entity", u8"重新绑定选中实体");
		ImGui::EndDisabled();
		ImGui::SameLine();
		const bool isOwner = (binding.targetGuid.empty() || binding.targetGuid == "owner") && binding.scenePathHint.empty();
		ImGui::BeginDisabled(isOwner);
		const bool rebindOwner = VansEditorWidgets::HistoryButton("Rebind owner entity", u8"绑定实例所属实体");
		ImGui::EndDisabled();
		if (rebindSelected || rebindOwner)
		{
			binding.targetGuid = rebindOwner ? "owner" : selected;
			binding.scenePathHint.clear();
			changed = true;
		}
		break;
	}
	case VansTimelineBindingKind::SceneComponent:
	case VansTimelineBindingKind::UIComponent:
		if (auto selected = PickSelectedEntityComponent("Rebind selected component", u8"改绑选中实体的组件", &binding))
		{
			binding.targetGuid = std::move(selected->targetGuid);
			binding.componentGuid = std::move(selected->componentGuid);
			binding.componentType = std::move(selected->componentType);
			binding.scenePathHint.clear();
			changed = true;
		}
		break;
	case VansTimelineBindingKind::Asset:
		changed |= DrawAssetReference(u8"绑定资源", "/bindingAsset", Vans::EditorAPI::AssetType::Unknown,
			binding.assetGuid, binding.assetPath);
		break;
	case VansTimelineBindingKind::RuntimeObject:
	case VansTimelineBindingKind::External:
		if (!binding.assetGuid.empty()) ImGui::TextWrapped(u8"资源  %s", binding.assetGuid.c_str());
		if (!binding.assetPath.empty()) ImGui::TextWrapped("%s", binding.assetPath.c_str());
		break;
	}
	return changed;
}

void VansTimelineEditorWindow::DrawInspector()
{
	VansEditorWidgets::PanelHeader(u8"属性", VansEditorIcon::Settings);
	Vans::VansTimelineAsset asset = m_Edit.Asset();
	bool changed = false;
	if (m_Selection.kind == SelectionKind::Asset)
	{
		changed |= VansEditorWidgets::PropertyRow(u8"时长 (Ticks)", [&] { return ImGui::InputScalar("Duration", ImGuiDataType_S64, &asset.durationTicks); });
		changed |= VansEditorWidgets::PropertyRow(u8"播放起点", [&] { return ImGui::InputScalar("Playback start", ImGuiDataType_S64, &asset.playbackRange.startTick); });
		changed |= VansEditorWidgets::PropertyRow(u8"播放终点", [&] { return ImGui::InputScalar("Playback end", ImGuiDataType_S64, &asset.playbackRange.endTick); });
		VansEditorWidgets::GroupHeader(u8"绑定");
		for (const auto& binding : asset.bindings)
			if (VansEditorWidgets::IconSelectable(binding.id.c_str(),
				binding.displayName.empty() ? binding.id.c_str() : binding.displayName.c_str(), VansEditorIcon::Scene))
				m_Selection = { SelectionKind::Binding, binding.id };
		ImGui::BeginDisabled(Vans::VansEditorSelectionService::Get().EntityGuid().empty());
		const bool addBinding = VansEditorWidgets::HistoryButton("Add selected entity binding", u8"添加选中实体");
		ImGui::EndDisabled();
		if (addBinding)
		{
			AddSelectedEntityBinding();
			return;
		}
		ImGui::SameLine();
		if (VansEditorWidgets::HistoryButton("Add owner binding", u8"添加实例所属实体"))
		{
			Vans::VansTimelineBinding binding;
			binding.targetGuid = "owner";
			binding.displayName = u8"实例所属实体";
			AddBindingForTarget(std::move(binding));
			return;
		}
		if (auto component = PickSelectedEntityComponent("Add component binding", u8"添加选中实体的组件"))
		{
			AddBindingForTarget(std::move(*component));
			return;
		}
		Vans::VansTimelineBinding resource;
		if (DrawAssetReference(u8"添加资源绑定", "/addBindingAsset", Vans::EditorAPI::AssetType::Unknown,
			resource.assetGuid, resource.assetPath) && !resource.assetGuid.empty())
		{
			resource.kind = VansTimelineBindingKind::Asset;
			const auto entry = m_ActiveAPI->ResolveAssetGuid(resource.assetGuid);
			if (entry.found) resource.displayName = entry.asset.name;
			AddBindingForTarget(std::move(resource));
			return;
		}
	}
	else if (m_Selection.kind == SelectionKind::Binding)
	{
		const auto binding = std::find_if(asset.bindings.begin(), asset.bindings.end(),
			[&](const auto& entry) { return entry.id == m_Selection.id; });
		if (binding == asset.bindings.end()) { m_Selection = {}; return; }
		changed |= DrawBindingInspector(*binding);
	}
	else if (m_Selection.kind == SelectionKind::Track)
	{
		Vans::VansTimelineTrack* track = FindTrack(asset);
		if (!track) { m_Selection = {}; return; }
		const auto* descriptor = Vans::VansTimelineTrackDescriptorRegistry::Find(
			m_TrackDescriptors, track->type);
		const bool propertyTrack = track->type.stableName == Vans::TimelineNames::Property;
		const auto* propertyName = propertyTrack
			? Vans::VansTimelineFindSourceField(track->extensionData, "descriptorId") : nullptr;
		ImGui::Text("%s", descriptor ? descriptor->displayName.c_str() : track->type.stableName.c_str());
		changed |= DrawTextProperty(u8"名称", "Name", track->name);
		changed |= VansEditorWidgets::BooleanProperty("Enabled", u8"启用", &track->enabled);
		changed |= VansEditorWidgets::BooleanProperty("Locked", u8"锁定", &track->locked);
		changed |= VansEditorWidgets::PropertyRow(u8"优先级", [&] { return ImGui::InputInt("Priority", &track->priority); });
		if (descriptor && descriptor->binding != Vans::VansTimelineBindingRequirement::None)
		{
			const auto& bindings = asset.bindings;
			const auto selected = std::find_if(bindings.begin(), bindings.end(),
				[&](const auto& binding) { return binding.id == track->bindingId; });
			const char* caption = selected == bindings.end() ? u8"无绑定"
				: (selected->displayName.empty() ? selected->id.c_str() : selected->displayName.c_str());
			if (VansEditorWidgets::VansPropertyCombo combo("Track binding", caption, 0, u8"目标绑定"); combo)
			{
				if (descriptor->binding == Vans::VansTimelineBindingRequirement::Optional &&
					ImGui::Selectable(u8"无绑定", track->bindingId.empty()))
				{
					track->bindingId.clear();
					changed = true;
				}
				for (const auto& binding : bindings)
				{
					const auto accessors = propertyTrack ? m_Edit.PropertyAccessorsForBinding(binding)
						: std::vector<std::string_view>{};
					const bool compatible = !propertyTrack || (propertyName &&
						std::find(accessors.begin(), accessors.end(), propertyName->stringValue) != accessors.end());
					if (ImGui::Selectable(((binding.displayName.empty() ? binding.id : binding.displayName) +
						"###" + binding.id).c_str(), track->bindingId == binding.id,
						compatible ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled))
					{
						track->bindingId = binding.id;
						changed = true;
					}
				}
			}
			if (propertyTrack && selected != bindings.end())
			{
				std::string_view accessorSelection;
				ImGui::BeginDisabled(track->locked);
				if (VansEditorWidgets::VansPropertyCombo combo("Track property",
					propertyName ? propertyName->stringValue.c_str() : u8"选择属性", 0, u8"属性"); combo)
					for (const auto name : m_Edit.PropertyAccessorsForBinding(*selected))
					{
						const bool current = propertyName && name == propertyName->stringValue;
						if (ImGui::Selectable(name.data(), current) && !current) accessorSelection = name;
						if (current) ImGui::SetItemDefaultFocus();
					}
				ImGui::EndDisabled();
				if (!accessorSelection.empty())
				{
					ApplyEditResult(m_Edit.SetPropertyTrackAccessor(track->id, accessorSelection));
					return;
				}
			}
		}
		ImGui::BeginDisabled(track->locked);
		ImGui::PushID(track->id.c_str());
		bool extensionChanged = false;
		if (!propertyTrack)
		{
			if (descriptor && descriptor->schema)
				extensionChanged = DrawExtensionFields(*descriptor->schema, track->extensionData);
			else
				DrawSerializedValue(u8"轨道参数###Extension data", track->extensionData, true);
		}
		ImGui::PopID();
		ImGui::EndDisabled();
		if (extensionChanged)
		{
			ApplyEditResult(m_Edit.SetExtensionData(track->id, {}, std::move(track->extensionData)));
			return;
		}
		if (descriptor && descriptor->supportsSections && !track->locked &&
			VansEditorWidgets::HistoryButton("Add Section at Playhead", u8"在播放头处添加片段"))
		{
			AddSectionAtPlayhead(track->id);
			return;
		}
	}
	else if (m_Selection.kind == SelectionKind::Section)
	{
		Vans::VansTimelineSection* section = FindSection(asset);
		if (!section) { m_Selection = {}; return; }
		const auto& track = *FindTrack(asset);
		const auto* descriptor = Vans::VansTimelineTrackDescriptorRegistry::Find(m_TrackDescriptors, track.type);
		const bool locked = track.locked || section->locked;
		ImGui::BeginDisabled(locked);
		changed |= DrawTextProperty(u8"名称", "Name", section->name);
		changed |= DrawTickProperty(u8"起点", "Start", section->startTick);
		changed |= DrawTickProperty(u8"时长 (Ticks)", "Duration", section->durationTicks);
		if (section->sourceOffsetTicks != 0.0)
			ImGui::Text(u8"源时钟偏移 %.6g Ticks", section->sourceOffsetTicks);
		if (section->playRate != 1.0 || section->reverse)
			ImGui::Text(u8"播放速率 %.4g×", section->reverse ? -section->playRate : section->playRate);
		if (section->loopMode == Vans::VansTimelineLoopMode::Loop)
			ImGui::Text(u8"循环次数 %d", section->loopCount);
		else if (section->loopMode == Vans::VansTimelineLoopMode::PingPong)
			ImGui::Text(u8"往返次数 %d", section->loopCount);
		changed |= VansEditorWidgets::BooleanProperty("Active", u8"激活", &section->active);
		ImGui::EndDisabled();
		ImGui::BeginDisabled(track.locked);
		changed |= VansEditorWidgets::BooleanProperty("Locked", u8"锁定", &section->locked);
		ImGui::EndDisabled();
		ImGui::BeginDisabled(locked);
		if (descriptor && descriptor->sectionAssetType != Vans::EditorAPI::AssetType::Unknown)
		{
			changed |= DrawAssetReference(u8"片段资源", "/assetGuid", descriptor->sectionAssetType,
				section->assetGuid, section->assetPath);
			if (section->channels.empty() && (!section->assetGuid.empty() || !section->assetPath.empty()))
			{
				auto sourceStart = section->sourceInTick;
				if (DrawTickProperty(u8"源起点 (Ticks)", "Source in", sourceStart))
				{
					ImGui::EndDisabled();
					if (sourceStart < 0 || section->sourceInTick < 0)
						SetError(u8"源起点必须大于或等于 0");
					else ApplyEditResult(m_Edit.SlipSection(track.id, section->id, sourceStart - section->sourceInTick));
					return;
				}
			}
		}
		ImGui::PushID(section->id.c_str());
		std::optional<Vans::VansSerializedValue> extensionEdit;
		if (track.type.stableName != Vans::TimelineNames::Property && descriptor && descriptor->schema)
		{
			auto overrides = section->extensionData.value_or(Vans::VansSerializedValue::Object({}));
			if (DrawExtensionFields(*descriptor->schema, overrides, &track.extensionData))
				extensionEdit = std::move(overrides);
		}
		else if (section->extensionData)
			DrawSerializedValue(u8"轨道参数###Extension data", *section->extensionData, true);
		ImGui::PopID();
		ImGui::EndDisabled();
		if (extensionEdit)
		{
			ApplyEditResult(m_Edit.SetExtensionData(track.id, section->id, std::move(*extensionEdit)));
			return;
		}
		for (auto& channel : section->channels)
			ImGui::Text("%s  (%zu keys)", channel.name.c_str(), channel.keys.size());
	}
	else if (m_Selection.kind == SelectionKind::Channel)
	{
		Vans::VansTimelineChannel* channel = FindChannel(asset);
		if (!channel || channel->id != m_Selection.id) { m_Selection = {}; return; }
		const bool locked = FindTrack(asset)->locked || FindSection(asset)->locked;
		ImGui::BeginDisabled(locked);
		changed |= DrawTextProperty(u8"名称", "Name", channel->name);
		ImGui::EndDisabled();
		ImGui::Text("Type: %s", Vans::VansTimelineSerialization::ValueTypeName(channel->type));
		ImGui::BeginDisabled(locked);
		const bool addKey = VansEditorWidgets::HistoryButton("Add Key at Playhead", u8"在播放头处添加关键帧");
		ImGui::EndDisabled();
		if (addKey)
		{
			AddKeyAtPlayhead();
			return;
		}
		for (const auto& key : channel->keys)
		{
			const auto label = std::to_string(key.tick) + "###" + key.id;
			if (ImGui::Selectable(label.c_str()))
				m_Selection = { SelectionKind::Key, key.id, m_Selection.trackId, m_Selection.sectionId, m_Selection.channelIndex };
		}
	}
	else if (m_Selection.kind == SelectionKind::Key)
	{
		Vans::VansTimelineKey* key = FindKey(asset);
		Vans::VansTimelineChannel* channel = FindChannel(asset);
		if (!key || !channel) { m_Selection = {}; return; }
		ImGui::BeginDisabled(FindTrack(asset)->locked || FindSection(asset)->locked);
		const auto beforeTick = key->tick;
		changed |= DrawTickProperty(u8"源位置 (Ticks)", "Tick", key->tick);
		if (beforeTick != key->tick) key->tick = std::clamp(key->tick, Vans::VansTimelineTick{ 0 },
			std::max<Vans::VansTimelineTick>(0, FindSection(asset)->KeyEndTick() - 1));
		const char* interpolation = InterpolationName(key->interpolation);
		const float interpolationRight = VansEditorWidgets::BeginPropertyValue(u8"插值");
		if (ImGui::BeginCombo("Interpolation", interpolation))
		{
			for (const auto candidate : { Vans::VansTimelineInterpolation::Constant, Vans::VansTimelineInterpolation::Linear,
				Vans::VansTimelineInterpolation::Auto, Vans::VansTimelineInterpolation::ClampedAuto,
				Vans::VansTimelineInterpolation::Cubic, Vans::VansTimelineInterpolation::Bezier, Vans::VansTimelineInterpolation::Slerp })
			{
				const bool selected = key->interpolation == candidate;
				if (ImGui::Selectable(InterpolationName(candidate), selected)) { key->interpolation = candidate; changed = true; }
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
		VansEditorWidgets::EndPropertyValue(interpolationRight);
		Vans::VansSerializedValue encoded = Vans::VansTimelineEncodeSourceValue(key->value);
		if (DrawSerializedValue(u8"值", encoded))
		{
			Vans::VansTimelineValue decoded;
			if (Vans::VansTimelineDecodeSourceValue(encoded, channel->type, decoded)) { key->value = std::move(decoded); changed = true; }
		}
		ImGui::EndDisabled();
	}
	else if (m_Selection.kind == SelectionKind::Marker)
	{
		const auto found = std::find_if(asset.markers.begin(), asset.markers.end(),
			[&](const auto& marker) { return marker.id == m_Selection.id; });
		if (found == asset.markers.end()) { m_Selection = {}; return; }
		changed |= DrawTextProperty(u8"标记名称", "Marker label", found->label);
		changed |= DrawTextProperty(u8"分类", "Marker category", found->category);
		changed |= DrawTickProperty(u8"位置 (Ticks)", "Tick", found->tick);
		ImGui::PushID(found->id.c_str());
		changed |= DrawMarkerEvent(*found);
		ImGui::PopID();
	}
	if (changed) ApplyAsset(std::move(asset));

	const auto& working = m_Edit.Asset();
	const auto* selectedTrack = FindTrack(working);
	const auto* selectedSection = FindSection(working);
	const bool copyable = (m_Selection.kind == SelectionKind::Track && selectedTrack) ||
		(m_Selection.kind == SelectionKind::Section && selectedSection);
	if (copyable)
	{
		ImGui::Separator();
		if (m_Selection.kind == SelectionKind::Section && DrawSectionCommands(*selectedTrack, *selectedSection))
			return;
		if (VansEditorWidgets::HistoryButton("Copy Timeline selection", u8"复制")) CopySelection();
		ImGui::SameLine();
		const bool canPaste = m_TrackClipboard || (m_SectionClipboard && selectedTrack && !selectedTrack->locked);
		ImGui::BeginDisabled(!canPaste);
		const bool paste = VansEditorWidgets::HistoryButton("Paste Timeline selection", u8"粘贴");
		ImGui::EndDisabled();
		if (paste) { PasteSelection(); return; }
		ImGui::SameLine();
	}
	if (copyable || m_Selection.kind == SelectionKind::Key)
	{
		const bool canDuplicate = m_Selection.kind == SelectionKind::Track ||
			(selectedTrack && !selectedTrack->locked && selectedSection && !selectedSection->locked);
		ImGui::BeginDisabled(!canDuplicate);
		const bool duplicate = VansEditorWidgets::HistoryButton("Duplicate Timeline selection", u8"创建副本");
		ImGui::EndDisabled();
		if (duplicate) DuplicateSelection();
	}
}

void VansTimelineEditorWindow::DeleteSelection()
{
	if (m_Selection.kind == SelectionKind::Asset || m_Selection.id.empty()) return;
	const auto& asset = m_Edit.Asset();
	if (const auto* track = FindTrack(asset); track && track->locked) return;
	if (const auto* section = FindSection(asset); section && section->locked) return;
	const auto result = m_Edit.RemoveObject(m_Selection.id);
	if (ApplyEditResult(result)) m_Selection = {};
}

void VansTimelineEditorWindow::CopySelection()
{
	const auto& asset = m_Edit.Asset();
	if (m_Selection.kind == SelectionKind::Track)
		if (auto* track = FindTrack(asset)) { m_TrackClipboard = *track; m_SectionClipboard.reset(); }
	if (m_Selection.kind == SelectionKind::Section)
		if (auto* section = FindSection(asset)) { m_SectionClipboard = *section; m_TrackClipboard.reset(); }
}

void VansTimelineEditorWindow::PasteSelection()
{
	if (m_TrackClipboard)
	{
		const auto result = m_Edit.PasteTrack(*m_TrackClipboard);
		if (ApplyEditResult(result)) m_Selection = { SelectionKind::Track, result.objectId };
	}
	else if (m_SectionClipboard)
	{
		const auto& asset = m_Edit.Asset();
		const auto* track = FindTrack(asset);
		if (!track) return;
		const auto trackId = track->id;
		const auto result = m_Edit.PasteSection(trackId, *m_SectionClipboard, m_Playhead);
		if (ApplyEditResult(result)) m_Selection = { SelectionKind::Section, result.objectId, trackId };
	}
}

void VansTimelineEditorWindow::DuplicateSelection()
{
	if (m_Selection.kind == SelectionKind::Key)
	{
		const auto& asset = m_Edit.Asset();
		const auto* key = FindKey(asset);
		if (!key || FindTrack(asset)->locked || FindSection(asset)->locked) return;
		const auto result = m_Edit.DuplicateKeys({ m_Selection.id },
			Vans::VansTimelineTime::FrameToTick(1, m_Edit.Asset().timebase));
		if (ApplyEditResult(result)) m_Selection.id = result.objectId;
	}
	else if (m_Selection.kind == SelectionKind::Track)
	{
		const auto& asset = m_Edit.Asset();
		const auto* track = FindTrack(asset);
		if (!track) return;
		const auto result = m_Edit.PasteTrack(*track);
		if (ApplyEditResult(result)) m_Selection = { SelectionKind::Track, result.objectId };
	}
	else if (m_Selection.kind == SelectionKind::Section)
	{
		const auto& asset = m_Edit.Asset();
		const auto* section = FindSection(asset);
		if (!section || section->locked) return;
		const auto trackId = m_Selection.trackId;
		const auto result = m_Edit.DuplicateSection(trackId, section->id, m_Playhead - section->startTick);
		if (ApplyEditResult(result)) m_Selection = { SelectionKind::Section, result.objectId, trackId };
	}
}

void VansTimelineEditorWindow::HandleShortcuts()
{
	if (m_PlayModeAPI->GetPlayState() != Vans::EditorAPI::EnginePlayState::Edit ||
		ImGui::GetIO().WantTextInput)
		return;

	const auto commands = VansEditorShellCommandController::PollAuthoringShortcuts(ImGuiInputFlags_RouteFocused);
	if (commands.save) Save();
	else if (commands.undo) ApplyHistory(false);
	else if (commands.redo) ApplyHistory(true);

	if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C)) CopySelection();
	if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_V)) PasteSelection();
	if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_D)) DuplicateSelection();
	if (ImGui::Shortcut(ImGuiKey_Delete)) DeleteSelection();
}

void VansTimelineEditorWindow::Save()
{
	const auto result = m_Edit.Save(*m_ActiveAPI);
	if (!result) SetError(result.message);
	else m_LastError = result.previewError.empty() ? std::string{} : "Timeline saved. " + result.previewError;
}

void VansTimelineEditorWindow::ApplyHistory(bool redo)
{
	ApplyEditResult(redo ? m_Edit.Redo() : m_Edit.Undo());
}

void VansTimelineEditorWindow::DrawCurves()
{
	const auto* channel = (m_Selection.kind == SelectionKind::Channel || m_Selection.kind == SelectionKind::Key)
		? FindChannel(m_Edit.Asset()) : nullptr;
	ImGui::TextUnformatted(u8"曲线 · 源时间");
	if (!channel || channel->keys.empty())
	{
		ImGui::TextDisabled(u8"选择带关键帧的数值通道以查看曲线");
		return;
	}
	const auto components = [](const Vans::VansTimelineValue& value, std::array<double, 4>& result) -> std::size_t {
		return std::visit([&](const auto& item) -> std::size_t {
			using Type = std::decay_t<decltype(item)>;
			if constexpr (std::is_arithmetic_v<Type>) { result[0] = static_cast<double>(item); return 1; }
			else if constexpr (std::is_same_v<Type, Vans::VansTimelineVec2> || std::is_same_v<Type, Vans::VansTimelineVec3> ||
				std::is_same_v<Type, Vans::VansTimelineVec4> || std::is_same_v<Type, Vans::VansTimelineQuaternion> ||
				std::is_same_v<Type, Vans::VansTimelineColorLinear> || std::is_same_v<Type, Vans::VansTimelineColorSrgb>)
			{ std::copy(item.value.begin(), item.value.end(), result.begin()); return item.value.size(); }
			else return 0;
		}, value);
	};
	std::array<double, 4> first{};
	const auto count = components(channel->keys.front().value, first);
	if (!count) { ImGui::TextDisabled(u8"当前通道没有数值曲线"); return; }
	ImGui::SameLine(); ImGui::TextDisabled("%s", channel->name.c_str());
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const ImVec2 size(std::max(1.0f, ImGui::GetContentRegionAvail().x), std::max(1.0f, ImGui::GetContentRegionAvail().y));
	const int sampleCount = std::clamp(static_cast<int>(size.x), 2, 512);
	std::array<std::array<double, 4>, 512> samples{};
	double minimum = std::numeric_limits<double>::max(), maximum = std::numeric_limits<double>::lowest();
	const auto start = channel->keys.front().tick;
	const long double span = static_cast<long double>(channel->keys.back().tick) - start;
	// 与运行时共用采样器；采样量按画面宽度限制，不复制或改写作者关键帧。
	for (int sample = 0; sample < sampleCount; ++sample)
	{
		const auto tick = static_cast<VansTimelineTick>(start + span * sample / (sampleCount - 1));
		const auto value = Vans::VansTimelineEvaluator::SampleChannel(*channel, tick);
		if (!value || components(*value, samples[sample]) != count) return;
		for (std::size_t component = 0; component < count; ++component)
		{
			if (!std::isfinite(samples[sample][component])) return;
			minimum = std::min(minimum, samples[sample][component]); maximum = std::max(maximum, samples[sample][component]);
		}
	}
	if (maximum == minimum) { minimum -= 1.0; maximum += 1.0; }
	const double padding = (maximum - minimum) * 0.08;
	minimum -= padding; maximum += padding;
	auto* draw = ImGui::GetWindowDrawList();
	const ImU32 grid = ImGui::GetColorU32(ImGuiCol_Border);
	for (int line = 0; line <= 4; ++line)
	{
		const float y = origin.y + size.y * line / 4.0f;
		draw->AddLine(ImVec2(origin.x, y), ImVec2(origin.x + size.x, y), grid);
	}
	const ImU32 colors[] = { IM_COL32(218, 124, 101, 255), IM_COL32(144, 185, 119, 255),
		IM_COL32(117, 167, 211, 255), IM_COL32(193, 160, 211, 255) };
	for (std::size_t component = 0; component < count; ++component)
		for (int sample = 1; sample < sampleCount; ++sample)
		{
			const auto point = [&](int index) { return ImVec2(origin.x + size.x * index / (sampleCount - 1),
				origin.y + size.y * static_cast<float>((maximum - samples[index][component]) / (maximum - minimum))); };
			draw->AddLine(point(sample - 1), point(sample), colors[component], 1.0f);
		}
	ImGui::Dummy(size);
	if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"只读曲线；插值与运行时一致。关键帧与切线在右侧属性中编辑。\n源时间：%lld — %lld",
		static_cast<long long>(start), static_cast<long long>(channel->keys.back().tick));
}

void VansTimelineEditorWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	if (!m_IsOpen) return;
	m_RowHeight=std::max(VansEditorTheme::Metrics().rowHeight,ImGui::GetFrameHeight());
	m_ActiveAPI = &editorAPI;
	m_PlayModeAPI = &static_cast<Vans::EditorAPI::IPlayModeEditorAPI&>(editorAPI);
	if (m_Preview.Poll())
		m_Playhead = m_Preview.CurrentTick();
	if (!m_Edit.HasConflict() && m_Edit.NeedsReload()) ReloadWorkingCopy();
	const bool conflict = m_Edit.HasConflict();
	if (conflict) m_CanvasDrag = {};
	bool revealDeferred = false;
	bool open = true;
	VansEditorWidgets::PrepareDocumentWindow();
	const bool visible = ImGui::Begin("Timeline Editor", &open, ImGuiWindowFlags_MenuBar);
	const ImGuiID documentDock = ImGui::GetWindowDockID();
	if (m_RevealWorkspace && !VansEditorWidgets::RevealCurrentDockTab()) revealDeferred = true;
	if (visible)
	{
		if (conflict)
		{
			ImGui::TextWrapped("The shared Timeline changed. This draft has been kept.");
			if (ImGui::Button("Discard Draft and Reload")) ReloadWorkingCopy();
		}
		ImGui::BeginDisabled(conflict);
		DrawToolbar();
		if (!conflict) HandleShortcuts();
		VansEditorWidgets::TaskSpacing();
		const float width = ImGui::GetContentRegionAvail().x;
		const auto& layout = VansEditorTheme::Metrics().animationLayout;
		const float outlinerWidth = width * layout.trackTreeRatio;
		const float canvasWidth = std::max(1.0f, width - outlinerWidth - ImGui::GetStyle().ItemSpacing.x);
		const float footer=ImGui::GetFrameHeightWithSpacing();
		const float contentHeight = std::max(1.0f, ImGui::GetContentRegionAvail().y - footer - ImGui::GetStyle().ItemSpacing.y);
		const float tracksHeight = std::max(1.0f, contentHeight * (1.0f - layout.curveRatio) - ImGui::GetStyle().ItemSpacing.y);
		if (ImGui::BeginChild("Timeline.Outliner", ImVec2(outlinerWidth, tracksHeight), false)) DrawOutliner();
		ImGui::EndChild(); ImGui::SameLine();
		if (ImGui::BeginChild("Timeline.Canvas", ImVec2(canvasWidth, tracksHeight), false)) DrawTimeline();
		ImGui::EndChild();
		if (ImGui::BeginChild("Timeline.Curves", ImVec2(0.0f, std::max(1.0f, contentHeight * layout.curveRatio)), false)) DrawCurves();
		ImGui::EndChild();
		ImGui::EndDisabled();
		if (!m_LastError.empty()) ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error), "%s", m_LastError.c_str());
		else
		{
			const auto displayPath = std::filesystem::path(m_Path).u8string();
			ImGui::Text("%s%s | %s | tick %lld", m_Edit.IsDirty() ? "Modified | " : "",
				displayPath.c_str(), FormatTick(m_Playhead).c_str(), static_cast<long long>(m_Playhead));
		}
	}
	ImGui::End();
	if (!open) { Close(); return; }
	// 属性始终由同一文档绘制，主 Timeline Tab 暂不可见时仍可使用右侧面板。
	VansEditorWidgets::PrepareCompanionWindow("Inspector");
	const bool propertiesVisible = ImGui::Begin("Timeline Properties");
	// 用户把两区放进同一 Tab 组时优先显示文档，辅助区不能反过来抢走主画布。
	if (m_RevealWorkspace)
	{
		if (documentDock && ImGui::GetWindowDockID() == documentDock)
			ImGui::SetWindowFocus("Timeline Editor");
		else if (!VansEditorWidgets::RevealCurrentDockTab()) revealDeferred = true;
	}
	if (propertiesVisible)
	{
		ImGui::BeginDisabled(conflict);
		if (!conflict) HandleShortcuts();
		if (ImGui::BeginChild("Timeline.Inspector", ImVec2(0, 0), false)) DrawInspector();
		ImGui::EndChild();
		ImGui::EndDisabled();
	}
	ImGui::End();
	m_RevealWorkspace = revealDeferred;
}
}
