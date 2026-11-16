#include "VansPcgSplineAuthoringSession.h"

#include "../VansAssetDocumentEditService.h"
#include "../VansAssetDocumentRegistry.h"
#include "../../AssetCore/VansAssetDatabase.h"
#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../PcgCore/Serialization/VansPcgSplineAssetCodec.h"
#include "../../PcgCore/VansPcgSplineEvaluator.h"
#include "../../TerrainCore/VansTerrainAsset.h"
#include <algorithm>

namespace Vans
{
bool VansPcgSplineAuthoringSession::MatchesContext(
	const std::string& projectRoot,
	std::uint64_t sceneRevision) const
{
	return m_ProjectRoot == projectRoot && m_SceneRevision == sceneRevision;
}

void VansPcgSplineAuthoringSession::ResetContext(
	std::string projectRoot,
	std::uint64_t sceneRevision)
{
	*this = VansPcgSplineAuthoringSession{};
	m_ProjectRoot = std::move(projectRoot);
	m_SceneRevision = sceneRevision;
}

bool VansPcgSplineAuthoringSession::BindAsset(
	const std::string& guid,
	VansAssetDatabase* database,
	const VansAssetObjectRepository& repository,
	VansAssetGuid unboundTerrain)
{
	if (guid == m_Guid) return false;
	++m_RequestId;
	m_Guid = guid;
	m_Document.reset();
	m_Dragging = false;
	m_RoadBeforeEdit.reset();
	m_RoadHistory.clear();
	m_NeedsBuild = false;
	m_PreviewKind = VansPcgSplinePreviewKind::Standard;
	m_ObservedDocumentState = 0;
	ClearSelection();
	m_ToolEnabled = false;
	m_Message.clear();
	m_Working = {};
	++m_WorkingStateId;
	m_Terrain.reset();

	VansAssetGuid assetGuid;
	VansAssetGuid::TryParse(guid, assetGuid);
	const auto record = database ? database->Find(assetGuid) : std::nullopt;
	if (record && record->type == VansAssetType::PcgSpline)
	{
		m_Document = VansAssetDocumentRegistry::Get().GetOrOpen(record->sourcePath);
		if (m_Document) m_Document->saveWithScene = true;
	}
	if (guid.empty() && unboundTerrain.IsValid())
	{
		m_Working.name = "Unbound splines";
		m_Working.terrain = unboundTerrain;
		m_Terrain = repository.ResolveLatest<VansTerrainAsset>(unboundTerrain);
		m_NeedsBuild = bool(m_Terrain);
	}
	return true;
}

bool VansPcgSplineAuthoringSession::SynchronizeDocument(
	const VansAssetObjectRepository& repository,
	bool editMode)
{
	if (!editMode)
	{
		m_ToolEnabled = false;
		return false;
	}
	if (!m_Document || m_ObservedDocumentState == m_Document->sourceDocument.CurrentStateId())
		return false;
	if (m_RoadBeforeEdit)
		CancelEdit();
	else if (m_Dragging)
		return false;

	const auto nextState = m_Document->sourceDocument.CurrentStateId();
	const bool roadEdit = IsRoadHistoryTransition(nextState);
	m_ObservedDocumentState = nextState;
	++m_WorkingStateId;
	if (!VansPcgSplineAssetCodec::Decode(
			m_Document->sourceDocument.SerializedRootSnapshot(), m_Working, m_Message))
		return false;
	m_Terrain = repository.ResolveLatest<VansTerrainAsset>(m_Working.terrain);
	m_NeedsBuild = bool(m_Terrain);
	m_PreviewKind = roadEdit ? VansPcgSplinePreviewKind::RoadCommit : VansPcgSplinePreviewKind::Standard;
	++m_RequestId;
	return true;
}

bool VansPcgSplineAuthoringSession::RequestPreview(
	const VansAssetObjectRepository& repository,
	std::shared_ptr<const VansTerrainAsset> terrainOverride,
	std::string& error,
	VansPcgSplinePreviewKind kind)
{
	if (kind != VansPcgSplinePreviewKind::RoadCommit && !m_Dragging && m_Document)
	{
		if (IsRoadHistoryTransition(m_Document->sourceDocument.CurrentStateId()))
			kind = VansPcgSplinePreviewKind::RoadCommit;
		++m_WorkingStateId;
		if (!VansPcgSplineAssetCodec::Decode(
			m_Document->sourceDocument.SerializedRootSnapshot(), m_Working, m_Message))
		{
			error = m_Message;
			return false;
		}
	}
	m_Terrain = repository.ResolveLatest<VansTerrainAsset>(m_Working.terrain);
	if (terrainOverride) m_Terrain = std::move(terrainOverride);
	if (!m_Terrain)
	{
		error = "Spline terrain is unavailable.";
		return false;
	}
	m_NeedsBuild = true;
	m_PreviewKind = kind;
	++m_RequestId;
	if (m_Document)
		m_ObservedDocumentState = m_Document->sourceDocument.CurrentStateId();
	error.clear();
	return true;
}

void VansPcgSplineAuthoringSession::NotifyTerrainHeightChanged(
	VansPcgTerrainPreviewScheduler::Clock::time_point now)
{
	m_TerrainPreviewScheduler.NotifyHeightChanged(now);
}

bool VansPcgSplineAuthoringSession::IsTerrainPreviewRequestDue(
	bool buildInFlight,
	VansPcgTerrainPreviewScheduler::Clock::time_point now) const
{
	return m_TerrainPreviewScheduler.IsRequestDue(buildInFlight, now);
}

std::uint32_t VansPcgSplineAuthoringSession::RequestPendingTerrainPreview(
	const VansAssetObjectRepository& repository,
	std::shared_ptr<const VansTerrainAsset> terrainOverride,
	bool buildInFlight,
	std::string& error,
	VansPcgTerrainPreviewScheduler::Clock::time_point now)
{
	if (!m_TerrainPreviewScheduler.IsRequestDue(buildInFlight, now))
	{
		error.clear();
		return 0;
	}
	if (!RequestPreview(repository, std::move(terrainOverride), error))
		return 0;
	return m_TerrainPreviewScheduler.MarkRequestSubmitted(now);
}

VansPcgSplineBuildRequest VansPcgSplineAuthoringSession::TakeBuildRequest()
{
	if (!m_NeedsBuild || !m_Terrain) return {};
	m_NeedsBuild = false;
	return {m_Working, m_Terrain, m_RequestId, m_PreviewKind};
}

bool VansPcgSplineAuthoringSession::BeginEdit(const std::string& splineId, std::string& error)
{
	if (m_Dragging)
	{
		error = "A spline edit is already active.";
		return false;
	}
	const auto spline = std::find_if(m_Working.splines.begin(), m_Working.splines.end(),
		[&](const auto& value) { return value.id == splineId; });
	if (spline == m_Working.splines.end())
	{
		error = "The spline no longer exists.";
		return false;
	}
	if (spline->kind == VansPcgSplineKind::Road)
	{
		m_RoadBeforeEdit = *spline;
		m_RoadEditBaseWorkingStateId = m_WorkingStateId;
	}
	m_Dragging = true;
	error.clear();
	return true;
}

void VansPcgSplineAuthoringSession::CancelEdit()
{
	if (auto* road = FindEditedRoad(); road && m_WorkingStateId != m_RoadEditBaseWorkingStateId)
	{
		*road = std::move(*m_RoadBeforeEdit);
		++m_WorkingStateId;
	}
	m_RoadBeforeEdit.reset();
	m_Dragging = false;
}

VansPcgSpline* VansPcgSplineAuthoringSession::FindEditedRoad()
{
	if (!m_RoadBeforeEdit) return nullptr;
	const auto road = std::find_if(m_Working.splines.begin(), m_Working.splines.end(),
		[&](const auto& value) { return value.id == m_RoadBeforeEdit->id; });
	return road == m_Working.splines.end() ? nullptr : &*road;
}

bool VansPcgSplineAuthoringSession::ReplaceRoadDraft(VansPcgSpline road, std::string& error)
{
	auto* current = FindEditedRoad();
	if (!current || current->id != road.id)
	{
		error = "Begin an edit on this road before updating it.";
		return false;
	}
	if (road.points.size() != current->points.size() ||
		!std::equal(road.points.begin(), road.points.end(), current->points.begin(),
			[](const auto& a, const auto& b) { return a.id == b.id; }))
	{
		error = "Road point identities cannot change during a drag.";
		return false;
	}
	VansPcgSplineAsset draft;
	draft.splines.push_back(std::move(road));
	const auto validation = ValidatePcgSplineAsset(draft, false);
	if (!validation.empty())
	{
		error = validation.front();
		return false;
	}
	*current = std::move(draft.splines.front());
	++m_WorkingStateId;
	error.clear();
	return true;
}

bool VansPcgSplineAuthoringSession::CommitRoadDraft(bool& changed, std::string& error)
{
	changed = false;
	if (!m_Document || m_Document->sourceDocument.CurrentStateId() != m_ObservedDocumentState)
	{
		CancelEdit();
		error = "Spline changed in another editor. Reload the selection.";
		return false;
	}
	auto* road = FindEditedRoad();
	if (!road)
	{
		error = "The edited road no longer exists.";
		return false;
	}
	if (m_WorkingStateId == m_RoadEditBaseWorkingStateId)
	{
		CancelEdit();
		return true;
	}
	VansPcgSplineAsset comparison;
	comparison.splines.push_back(*m_RoadBeforeEdit);
	VansPcgSplineEvaluator::ResolveAutoTangents(comparison.splines.front());
	VansSerializedValue before;
	VansSerializedValue after;
	if (!VansPcgSplineAssetCodec::Encode(comparison, before, error)) return false;
	comparison.splines.front() = *road;
	if (!VansPcgSplineAssetCodec::Encode(comparison, after, error)) return false;
	if (SerializedValuesEqual(before, after))
	{
		CancelEdit();
		return true;
	}
	const auto index = static_cast<std::size_t>(road - m_Working.splines.data());
	auto& document = m_Document->sourceDocument;
	const auto edit = VansAssetDocumentEditService::Set(document,
		{DocumentPropertySpace::AssetSource, "/splines/" + std::to_string(index)},
		std::move(FindObjectField(after, "splines")->arrayItems.front()));
	if (!edit)
	{
		error = edit.message;
		return false;
	}
	const auto beforeState = m_ObservedDocumentState;
	m_ObservedDocumentState = document.CurrentStateId();
	m_RoadHistory[m_ObservedDocumentState] = beforeState;
	m_Dragging = false;
	m_RoadBeforeEdit.reset();
	changed = true;
	return true;
}

bool VansPcgSplineAuthoringSession::PublishAsset(
	VansPcgSplineAsset asset,
	bool commitDocument,
	std::string& error)
{
	if (!m_Document)
	{
		error = "Open an editable spline asset.";
		return false;
	}
	VansSerializedValue root;
	if (!VansPcgSplineAssetCodec::Encode(asset, root, error)) return false;
	if (commitDocument)
	{
		const auto edit = VansAssetDocumentEditService::ReplaceRoot(
			m_Document->sourceDocument, std::move(root));
		if (!edit)
		{
			error = edit.message;
			return false;
		}
		m_ObservedDocumentState = m_Document->sourceDocument.CurrentStateId();
		m_Dragging = false;
		m_RoadBeforeEdit.reset();
	}
	m_Working = std::move(asset);
	++m_WorkingStateId;
	error.clear();
	return true;
}

bool VansPcgSplineAuthoringSession::ReplaceDraft(VansPcgSplineAsset asset, std::string& error)
{
	if (!m_Dragging)
	{
		error = "Begin an edit before updating it.";
		return false;
	}
	return PublishAsset(std::move(asset), false, error);
}

bool VansPcgSplineAuthoringSession::CommitAsset(VansPcgSplineAsset asset, std::string& error,
	VansPcgSplinePreviewKind kind)
{
	const auto before = m_ObservedDocumentState;
	if (!PublishAsset(std::move(asset), true, error)) return false;
	if (kind == VansPcgSplinePreviewKind::RoadCommit)
		m_RoadHistory[m_ObservedDocumentState] = before;
	return true;
}

bool VansPcgSplineAuthoringSession::IsRoadHistoryTransition(std::uint64_t nextState) const
{
	const auto undo = m_RoadHistory.find(m_ObservedDocumentState);
	const auto redo = m_RoadHistory.find(nextState);
	return (undo != m_RoadHistory.end() && undo->second == nextState) ||
		(redo != m_RoadHistory.end() && redo->second == m_ObservedDocumentState);
}

bool VansPcgSplineAuthoringSession::FinishEdit(bool& roadChanged, std::string& error)
{
	roadChanged = false;
	if (m_RoadBeforeEdit)
	{
		if (!CommitRoadDraft(roadChanged, error)) return false;
	}
	else if (m_Dragging && !CommitAsset(m_Working, error)) return false;
	m_ToolEnabled = false;
	error.clear();
	return true;
}
}
