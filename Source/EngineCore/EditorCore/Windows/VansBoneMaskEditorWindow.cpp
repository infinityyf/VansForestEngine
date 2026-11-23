#include "../VansEditorShellCommandController.h"
#include "../VansEditorConfiguration.h"
#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "VansBoneMaskEditorWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"

#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../AssetCore/VansAssetGuid.h"
#include "../../AuthoringCore/VansAssetDocumentEditService.h"
#include "../../AuthoringCore/VansAssetDocumentRegistry.h"
#include "../../EngineAPILayer/Public/IAnimationEditorAPI.h"
#include "../../EngineAPILayer/Public/IAssetEditorAPI.h"
#include "../VansEditorAssetSaveService.h"

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <utility>

namespace VansGraphics
{
using VansBoneMaskRuleMode = Vans::EditorAPI::VansBoneMaskRuleModeDTO;
using VansBoneMaskFalloff = Vans::EditorAPI::VansBoneMaskFalloffDTO;
using VansBoneMaskDiagnosticSeverity = Vans::EditorAPI::VansBoneMaskDiagnosticSeverityDTO;
using VansBoneMaskBranchRule = Vans::EditorAPI::VansBoneMaskRuleDTO;

namespace
{
	std::string Lower(std::string value)
	{
		std::transform(value.begin(), value.end(), value.begin(),
			[](unsigned char character) { return static_cast<char>(std::tolower(character)); });
		return value;
	}

	bool EditString(const char* id, const char* label, std::string& value)
	{
		return VansEditorWidgets::CompactPropertyRow(label, [&] { return ImGui::InputText(id, &value); });
	}

	const char* RuleModeName(VansBoneMaskRuleMode mode)
	{
		return mode == VansBoneMaskRuleMode::Include ? "Include" : "Exclude";
	}

	VansBoneMaskBranchRule MakeBranchRule(VansBoneMaskRuleMode mode, const std::string& rootBone)
	{
		VansBoneMaskBranchRule rule;
		rule.id = Vans::VansAssetGuid::New().ToString();
		rule.mode = mode;
		rule.rootBone = rootBone;
		rule.falloff = VansBoneMaskFalloff::Constant;
		return rule;
	}

	template<typename Weights>
	auto FindBoneOverride(Weights& weights, const Vans::EditorAPI::AssetSkeletonBoneSnapshot& bone)
	{
		for (const auto* key : { &bone.authoringKey, &bone.canonicalPath, &bone.guid })
			if (!key->empty())
				if (const auto found = weights.find(*key); found != weights.end())
					return found;
		return weights.end();
	}

	template<typename Weights>
	bool ClearBoneOverride(Weights& weights, const Vans::EditorAPI::AssetSkeletonBoneSnapshot& bone)
	{
		bool removed = false;
		for (const auto* key : { &bone.authoringKey, &bone.canonicalPath, &bone.guid })
			if (!key->empty())
				removed |= weights.erase(*key) != 0;
		return removed;
	}

	template<typename Weights, typename Value>
	void SetBoneOverride(Weights& weights, const Vans::EditorAPI::AssetSkeletonBoneSnapshot& bone, const Value& value)
	{
		const auto found = FindBoneOverride(weights, bone);
		const std::string key = found == weights.end() ? bone.authoringKey : found->first;
		ClearBoneOverride(weights, bone);
		weights.emplace(key, value);
	}

	float PreviewWeight(const Vans::EditorAPI::BoneMaskCompileResult& compiled, std::size_t index)
	{
		if (index >= compiled.weights.size() || index >= compiled.channelWeights.size())
			return 0.0f;
		const auto& channels = compiled.channelWeights[index];
		return compiled.weights[index] * *std::max_element(channels.begin(), channels.end());
	}

	ImU32 WeightColor(float weight)
	{
		weight = std::clamp(weight, 0.0f, 1.0f);
		return ImGui::ColorConvertFloat4ToU32(ImVec4(
			0.08f + 0.92f * weight,
			0.18f + 0.55f * (1.0f - std::fabs(weight * 2.0f - 1.0f)),
			0.95f - 0.82f * weight,
			1.0f));
	}
}

void VansBoneMaskEditorWindow::Open(const std::string& boneMaskPath)
{
	if (m_IsOpen && (m_WorkingDirty || (m_Document && m_Document->IsDirty())))
	{
		m_LastError = "Save or discard the current Bone Mask before opening another asset";
		return;
	}
	Close();
	m_Path = boneMaskPath;
	m_Document = Vans::VansAssetDocumentRegistry::Get().GetOrOpen(m_Path);
	if (!m_Document || !m_Document->sourceDocument.IsLoaded())
	{
		if (m_LastError.empty())
			m_LastError = m_Document ? m_Document->lastError : "Failed to open Bone Mask document";
		m_Document.reset();
		m_Path.clear();
		return;
	}
	m_IsOpen = true;
	m_CloseRequested = false;
	m_NeedsDecode = true;
	m_WorkingDirty = false;
	m_SelectedBones.clear();
	m_SelectedRule = m_Asset.branchRules.empty() ? -1 : 0;
	m_Skeleton = {};
	m_Compiled = {};
	m_LastError.clear();
}

void VansBoneMaskEditorWindow::Close()
{
	if (m_IsOpen && (m_WorkingDirty || (m_Document && m_Document->IsDirty())))
	{
		m_CloseRequested = true;
		return;
	}
	m_IsOpen = false;
	m_CloseRequested = false;
	m_NeedsDecode = false;
	m_WorkingDirty = false;
	m_Path.clear();
	m_Document.reset();
	m_AnimationAPI = nullptr;
	m_AssetAPI = nullptr;
	m_DocumentStateId = 0;
	m_Asset = {};
	m_Compiled = {};
	m_Skeleton = {};
	m_BoneRoots.clear();
	m_BoneChildren.clear();
	m_SelectedBones.clear();
	m_SelectedRule = -1;
}

bool VansBoneMaskEditorWindow::DecodeDocument()
{
	if (!m_Document || !m_Document->sourceDocument.IsLoaded())
		return false;
	if (!m_AnimationAPI)
	{
		m_LastError = "Bone Mask authoring API is not available";
		return false;
	}
	const auto state = m_Document->sourceDocument.CurrentStateId();
	const nlohmann::json root = Vans::EncodeSerializedValueJson<nlohmann::json>(
		m_Document->sourceDocument.SerializedRootSnapshot());
	auto decoded = m_AnimationAPI->DecodeBoneMaskDocument(root.dump());
	if (!decoded.success)
	{
		m_LastError = decoded.message;
		return false;
	}
	m_Asset = std::move(decoded.document);
	if (m_NeedsDecode && !m_Asset.branchRules.empty())
		m_SelectedRule = 0;
	m_NeedsDecode = false;
	m_DocumentStateId = state;
	m_WorkingDirty = false;
	if (m_SelectedRule >= static_cast<int>(m_Asset.branchRules.size()))
		m_SelectedRule = m_Asset.branchRules.empty() ? -1 : static_cast<int>(m_Asset.branchRules.size()) - 1;
	m_LastError.clear();
	if (m_Skeleton.assetGuid != m_Asset.previewSkeletonGuid)
		RefreshSkeleton();
	else
		Recompile();
	return true;
}

bool VansBoneMaskEditorWindow::HasDocumentConflict() const
{
	return m_WorkingDirty && m_Document &&
		m_DocumentStateId != m_Document->sourceDocument.CurrentStateId();
}

bool VansBoneMaskEditorWindow::CommitDocument()
{
	if (!m_WorkingDirty)
		return true;
	if (!m_Document)
	{
		m_LastError = "Bone Mask document is not available";
		return false;
	}
	if (!m_AnimationAPI)
	{
		m_LastError = "Bone Mask authoring API is not available";
		return false;
	}
	if (HasDocumentConflict())
	{
		m_LastError = "The shared Bone Mask changed. This draft has been kept.";
		return false;
	}
	const auto encoded = m_AnimationAPI->EncodeBoneMaskDocument(m_Asset);
	if (!encoded.success)
	{
		m_LastError = encoded.message;
		return false;
	}
	const nlohmann::json root = nlohmann::json::parse(encoded.canonicalJson);
	const auto result = Vans::VansAssetDocumentEditService::ReplaceRoot(
		m_Document->sourceDocument,
		Vans::DecodeSerializedValueJson(root), m_DocumentStateId);
	if (!result && result.message != "Asset property is unchanged")
	{
		m_LastError = result.message;
		return false;
	}
	m_DocumentStateId = m_Document->sourceDocument.CurrentStateId();
	m_WorkingDirty = false;
	m_LastError = result.previewError.empty() ? std::string{} : "Bone Mask draft updated. " + result.previewError;
	return true;
}

bool VansBoneMaskEditorWindow::Save(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	if (m_Skeleton.available && !m_Compiled.valid)
	{
		m_LastError = m_Compiled.message;
		return false;
	}
	if (!CommitDocument())
		return false;
	if (!m_Document)
	{
		m_LastError = "Bone Mask save API is not available";
		return false;
	}
	const auto result = Vans::VansEditorAssetSaveService::Get().SaveAsset(editorAPI, m_Document);
	if (!result)
	{
		m_LastError = result.message.empty() ? "Bone Mask save failed" : result.message;
		return false;
	}
	m_LastError = result.previewError.empty() ? std::string{} : "Bone Mask saved. " + result.previewError;
	return true;
}

bool VansBoneMaskEditorWindow::Undo()
{
	if (!m_Document)
		return false;
	if (m_WorkingDirty && !CommitDocument())
		return !HasDocumentConflict() && DecodeDocument();
	const auto result = Vans::VansAssetDocumentEditService::Undo(m_Document->sourceDocument);
	if (!result)
	{
		m_LastError = result.message;
		return false;
	}
	if (!DecodeDocument()) return false;
	if (!result.previewError.empty()) m_LastError = "Bone Mask history applied. " + result.previewError;
	return true;
}

bool VansBoneMaskEditorWindow::Redo()
{
	if (!m_Document || m_WorkingDirty)
		return false;
	const auto result = Vans::VansAssetDocumentEditService::Redo(m_Document->sourceDocument);
	if (!result)
	{
		m_LastError = result.message;
		return false;
	}
	if (!DecodeDocument()) return false;
	if (!result.previewError.empty()) m_LastError = "Bone Mask history applied. " + result.previewError;
	return true;
}

void VansBoneMaskEditorWindow::MarkEdited()
{
	m_WorkingDirty = true;
	m_LastError.clear();
	Recompile();
}

void VansBoneMaskEditorWindow::RefreshSkeleton()
{
	m_Skeleton = {};
	m_SelectedBones.clear();
	m_BoneRoots.clear();
	m_BoneChildren.clear();
	if (!m_AnimationAPI || m_Asset.previewSkeletonGuid.empty())
	{
		Recompile();
		return;
	}
	m_Skeleton = m_AnimationAPI->GetAssetSkeletonSnapshot(m_Asset.previewSkeletonGuid);
	m_BoneChildren.resize(m_Skeleton.bones.size());
	for (int index = 0; index < static_cast<int>(m_Skeleton.bones.size()); ++index)
	{
		const int parent = m_Skeleton.bones[index].parentIndex;
		if (parent < 0 || parent >= static_cast<int>(m_Skeleton.bones.size()) || parent == index)
			m_BoneRoots.push_back(index);
		else
			m_BoneChildren[parent].push_back(index);
	}
	Recompile();
}

void VansBoneMaskEditorWindow::Recompile()
{
	if (!m_Skeleton.available)
	{
		m_Compiled = {};
		return;
	}
	if (!m_AnimationAPI)
	{
		m_Compiled = {};
		return;
	}
	m_Compiled = m_AnimationAPI->CompileBoneMaskDocument(m_Asset, m_Skeleton);
}

void VansBoneMaskEditorWindow::SelectBone(int boneIndex)
{
	if (m_LockSelection || boneIndex < 0 || boneIndex >= static_cast<int>(m_Skeleton.bones.size()))
		return;
	if (ImGui::GetIO().KeyCtrl)
	{
		if (!m_SelectedBones.erase(boneIndex))
			m_SelectedBones.insert(boneIndex);
	}
	else
	{
		m_SelectedBones.clear();
		m_SelectedBones.insert(boneIndex);
	}
}

void VansBoneMaskEditorWindow::DrawBoneTreeNode(int boneIndex, const std::vector<bool>& visible)
{
	const bool filtered = !visible.empty();
	if (filtered && !visible[boneIndex])
		return;
	const auto& bone = m_Skeleton.bones[boneIndex];
	const float weight = PreviewWeight(m_Compiled, boneIndex);
	const auto& children = m_BoneChildren[boneIndex];
	const bool hasChildren = filtered
		? std::any_of(children.begin(), children.end(), [&](int child) { return visible[child]; })
		: !children.empty();
	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
	if (!hasChildren) flags |= ImGuiTreeNodeFlags_Leaf;
	if (m_SelectedBones.find(boneIndex) != m_SelectedBones.end()) flags |= ImGuiTreeNodeFlags_Selected;
	const auto expanded = std::find(m_Asset.editorExpandedBones.begin(),
		m_Asset.editorExpandedBones.end(), bone.authoringKey);
	if (filtered)
		ImGui::SetNextItemOpen(hasChildren, ImGuiCond_Always);
	else
		ImGui::SetNextItemOpen(expanded != m_Asset.editorExpandedBones.end(), ImGuiCond_Once);
	ImGui::PushID(boneIndex);
	ImGui::PushStyleColor(ImGuiCol_Text, WeightColor(weight));
	const bool open = ImGui::TreeNodeEx("bone", flags, "%s  %.2f", bone.name.c_str(), weight);
	ImGui::PopStyleColor();
	if (!bone.canonicalPath.empty() && bone.name != bone.authoringKey)
		ImGui::SetItemTooltip("%s", bone.canonicalPath.c_str());
	if (!filtered && ImGui::IsItemToggledOpen() && hasChildren && !bone.authoringKey.empty())
	{
		if (open && expanded == m_Asset.editorExpandedBones.end())
			m_Asset.editorExpandedBones.push_back(bone.authoringKey);
		else if (!open && expanded != m_Asset.editorExpandedBones.end())
			m_Asset.editorExpandedBones.erase(expanded);
		m_WorkingDirty = true;
	}
	if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) SelectBone(boneIndex);
	if (open)
	{
		for (int child : children)
			DrawBoneTreeNode(child, visible);
		ImGui::TreePop();
	}
	ImGui::PopID();
}

void VansBoneMaskEditorWindow::DrawSkeletonTree()
{
	VansEditorWidgets::GroupHeader(u8"骨骼层级");
	ImGui::SetNextItemWidth(-1.0f);
	ImGui::InputTextWithHint("##BoneSearch", u8"搜索骨骼…", m_Search, sizeof(m_Search));
	ImGui::Checkbox(u8"锁定选择###Lock Selection", &m_LockSelection);
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"仅显示有权重").x + ImGui::GetFrameHeight());
	ImGui::Checkbox(u8"仅显示有权重###Weighted Only", &m_ShowOnlyWeighted);
	VansGraphics::VansEditorWidgets::TaskSpacing();
	if (!m_Skeleton.available)
	{
		ImGui::TextDisabled(u8"请选择预览骨架模型。");
		return;
	}
	const bool filtered = *m_Search || m_ShowOnlyWeighted;
	std::vector<bool> visible;
	if (filtered)
	{
		const auto filter = Lower(m_Search);
		const int count = static_cast<int>(m_Skeleton.bones.size());
		visible.resize(count, false);
		std::vector<bool> active;
		if (m_ShowOnlyWeighted)
		{
			active.resize(count, false);
			for (const auto bone : m_Compiled.activeBones)
				if (bone < active.size()) active[bone] = true;
		}
		for (int index = 0; index < count; ++index)
		{
			const auto& bone = m_Skeleton.bones[index];
			if ((m_ShowOnlyWeighted && !active[index]) ||
				(!filter.empty() && Lower(bone.name).find(filter) == std::string::npos &&
					Lower(bone.authoringKey).find(filter) == std::string::npos))
				continue;
			for (int ancestor = index; ancestor >= 0 && ancestor < count && !visible[ancestor];
				ancestor = m_Skeleton.bones[ancestor].parentIndex)
				visible[ancestor] = true;
		}
		if (std::none_of(visible.begin(), visible.end(), [](bool value) { return value; }))
		{
			ImGui::TextDisabled(u8"没有匹配的骨骼。");
			return;
		}
		// 筛选分支自动展开，保留作者文档及未筛选视图的展开状态。
		ImGui::PushID("FilteredBones");
	}
	for (int root : m_BoneRoots)
		DrawBoneTreeNode(root, visible);
	if (filtered)
		ImGui::PopID();
}

void VansBoneMaskEditorWindow::DrawSkeletonPreview()
{
	VansEditorWidgets::GroupHeader(u8"绑定姿态权重");
	ImGui::TextDisabled(u8"拖动旋转，滚轮缩放");
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	ImVec2 size = ImGui::GetContentRegionAvail();
	size.y = std::max(size.y, 7.0f * ImGui::GetFontSize());
	ImGui::InvisibleButton("BoneMaskHeatmap", size,
		ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
	ImDrawList* draw = ImGui::GetWindowDrawList();
	const ImVec2 end(origin.x + size.x, origin.y + size.y);
	draw->AddRectFilled(origin, end, IM_COL32(21, 24, 31, 255));
	draw->AddRect(origin, end, IM_COL32(66, 72, 84, 255));
	if (!m_Skeleton.available || m_Skeleton.bones.empty())
	{
		draw->AddText(ImVec2(origin.x + 14.0f, origin.y + 14.0f), IM_COL32(155, 160, 170, 255),
			"No preview skeleton");
		return;
	}
	if (ImGui::IsItemHovered())
		m_PreviewZoom = std::clamp(m_PreviewZoom + ImGui::GetIO().MouseWheel * 0.08f, 0.2f, 3.0f);
	if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
	{
		m_PreviewYaw += ImGui::GetIO().MouseDelta.x * 0.01f;
		m_PreviewPitch = std::clamp(m_PreviewPitch + ImGui::GetIO().MouseDelta.y * 0.01f, -1.45f, 1.45f);
	}

	struct Point { float x; float y; float z; };
	std::vector<Point> points;
	points.reserve(m_Skeleton.bones.size());
	Point center{};
	for (const auto& bone : m_Skeleton.bones)
	{
		center.x += bone.bindPosition.x;
		center.y += bone.bindPosition.y;
		center.z += bone.bindPosition.z;
	}
	const float invCount = 1.0f / static_cast<float>(m_Skeleton.bones.size());
	center.x *= invCount; center.y *= invCount; center.z *= invCount;
	const float cy = std::cos(m_PreviewYaw), sy = std::sin(m_PreviewYaw);
	const float cp = std::cos(m_PreviewPitch), sp = std::sin(m_PreviewPitch);
	float radius = 0.0001f;
	for (const auto& bone : m_Skeleton.bones)
	{
		const float x = bone.bindPosition.x - center.x;
		const float y = bone.bindPosition.y - center.y;
		const float z = bone.bindPosition.z - center.z;
		const float rx = cy * x + sy * z;
		const float rz = -sy * x + cy * z;
		const float ry = cp * y - sp * rz;
		const float rz2 = sp * y + cp * rz;
		points.push_back({ rx, ry, rz2 });
		radius = std::max(radius, std::max(std::fabs(rx), std::fabs(ry)));
	}
	const float scale = 0.43f * std::min(size.x, size.y) * m_PreviewZoom / radius;
	const ImVec2 middle(origin.x + size.x * 0.5f, origin.y + size.y * 0.5f);
	std::vector<ImVec2> screen(points.size());
	for (std::size_t index = 0; index < points.size(); ++index)
		screen[index] = ImVec2(
			middle.x + points[index].x * scale,
			middle.y - points[index].y * scale);
	for (std::size_t index = 0; index < points.size(); ++index)
	{
		const int parent = m_Skeleton.bones[index].parentIndex;
		if (parent >= 0 && parent < static_cast<int>(points.size()))
		{
			const float weight = index < m_Compiled.weights.size() ? m_Compiled.weights[index] : 0.0f;
			draw->AddLine(screen[parent], screen[index], WeightColor(weight), 2.0f);
		}
	}
	int hovered = -1;
	float nearest = 9.0f * 9.0f;
	const ImVec2 mouse = ImGui::GetIO().MousePos;
	for (std::size_t index = 0; index < points.size(); ++index)
	{
		const float dx = screen[index].x - mouse.x;
		const float dy = screen[index].y - mouse.y;
		const float distance = dx * dx + dy * dy;
		if (distance < nearest) { nearest = distance; hovered = static_cast<int>(index); }
		const float weight = PreviewWeight(m_Compiled, index);
		const bool selected = m_SelectedBones.find(static_cast<int>(index)) != m_SelectedBones.end();
		draw->AddCircleFilled(screen[index], selected ? 5.5f : 3.5f, WeightColor(weight));
		if (selected) draw->AddCircle(screen[index], 7.0f, IM_COL32(255, 255, 255, 255), 0, 2.0f);
	}
	if (ImGui::IsItemHovered() && hovered >= 0)
	{
		const auto& bone = m_Skeleton.bones[hovered];
		if (hovered < static_cast<int>(m_Compiled.weights.size()) &&
			hovered < static_cast<int>(m_Compiled.channelWeights.size()))
		{
			const float weight = m_Compiled.weights[hovered];
			const auto& channels = m_Compiled.channelWeights[hovered];
			ImGui::SetTooltip(u8"%s\n位移 %.3f   旋转 %.3f   缩放 %.3f", bone.name.c_str(),
				weight * channels[0], weight * channels[1], weight * channels[2]);
		}
		else
			ImGui::SetTooltip("%s", bone.name.c_str());
		if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) SelectBone(hovered);
	}
	draw->AddRectFilled(ImVec2(origin.x + 10.0f, origin.y + size.y - 28.0f),
		ImVec2(origin.x + 150.0f, origin.y + size.y - 10.0f), IM_COL32(15, 18, 24, 210), 3.0f);
	draw->AddText(ImVec2(origin.x + 16.0f, origin.y + size.y - 26.0f), IM_COL32(90, 130, 245, 255), "0");
	draw->AddText(ImVec2(origin.x + 76.0f, origin.y + size.y - 26.0f), IM_COL32(235, 180, 75, 255), "weight");
	draw->AddText(ImVec2(origin.x + 132.0f, origin.y + size.y - 26.0f), IM_COL32(245, 75, 55, 255), "1");
}

void VansBoneMaskEditorWindow::AddRule(VansBoneMaskRuleMode mode)
{
	if (m_SelectedBones.empty() || !m_Skeleton.available)
	{
		m_LastError = "Select a skeleton bone before adding a branch rule";
		return;
	}
	const int boneIndex = *std::min_element(m_SelectedBones.begin(), m_SelectedBones.end());
	const auto& key = m_Skeleton.bones[boneIndex].authoringKey;
	if (key.empty())
	{
		m_LastError = "The selected bone has no unique identity";
		return;
	}
	m_Asset.branchRules.push_back(MakeBranchRule(mode, key));
	m_SelectedRule = static_cast<int>(m_Asset.branchRules.size()) - 1;
	MarkEdited();
}

void VansBoneMaskEditorWindow::ApplyTemplate(const char* templateName)
{
	if (!m_Skeleton.available)
	{
		m_LastError = "Choose a Preview Skeleton before applying a template";
		return;
	}
	const std::string requested = Lower(templateName);
	const int count = static_cast<int>(m_Skeleton.bones.size());
	std::vector<std::string> names;
	names.reserve(count);
	for (const auto& bone : m_Skeleton.bones)
		names.push_back(Lower(bone.name));
	const auto findBone = [&](std::initializer_list<const char*> tokens, int ancestor = -1)
	{
		for (bool exact : {true, false})
		{
			for (const char* token : tokens)
			{
				int match = -1;
				for (int index = 0; index < count; ++index)
				{
					if (m_Skeleton.bones[index].authoringKey.empty() ||
						(exact ? names[index] != token : names[index].find(token) == std::string::npos))
						continue;
					if (ancestor >= 0)
					{
						int parent = m_Skeleton.bones[index].parentIndex;
						while (parent >= 0 && parent < count && parent != ancestor)
							parent = m_Skeleton.bones[parent].parentIndex;
						if (parent != ancestor)
							continue;
					}
					if (match >= 0)
						return -1;
					match = index;
				}
				if (match >= 0)
					return match;
			}
		}
		return -1;
	};
	int root = -1;
	if (requested == "upper body") root = findBone({ "spine_01", "spine1", "spine", "chest" });
	else if (requested == "lower body") root = findBone({ "pelvis", "hips", "hip" });
	else if (requested == "left arm") root = findBone({ "upperarm_l", "leftarm", "l_upperarm", "arm_l" });
	else if (requested == "right arm") root = findBone({ "upperarm_r", "rightarm", "r_upperarm", "arm_r" });
	else if (requested == "left hand") root = findBone({ "hand_l", "lefthand", "l_hand" });
	else if (requested == "right hand") root = findBone({ "hand_r", "righthand", "r_hand" });
	if (root < 0)
	{
		m_LastError = std::string("Template could not find a compatible ") + templateName + " root bone";
		return;
	}
	int excludedSpine = -1;
	if (requested == "lower body")
	{
		excludedSpine = findBone({ "spine_01", "spine1", "spine", "chest" }, root);
		if (excludedSpine < 0)
		{
			m_LastError = "Lower Body requires a unique spine branch below the pelvis";
			return;
		}
	}
	m_Asset.defaultWeight = 0.0f;
	m_Asset.branchRules.clear();
	m_Asset.explicitWeights.clear();
	m_Asset.explicitChannelWeights.clear();
	m_Asset.branchRules.push_back(MakeBranchRule(VansBoneMaskRuleMode::Include, m_Skeleton.bones[root].authoringKey));
	if (excludedSpine >= 0)
		m_Asset.branchRules.push_back(MakeBranchRule(VansBoneMaskRuleMode::Exclude, m_Skeleton.bones[excludedSpine].authoringKey));
	m_SelectedRule = 0;
	MarkEdited();
}

void VansBoneMaskEditorWindow::DrawRulesPanel()
{
	VansEditorWidgets::GroupHeader(u8"遮罩设置");
	if (EditString("Name", u8"名称", m_Asset.name)) MarkEdited();
	const auto drawWeight = [&](const char* id, const char* label, float& value)
	{
		if (VansEditorWidgets::CompactPropertyRow(label, [&]
			{ return ImGui::SliderFloat(id, &value, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp); }))
			MarkEdited();
	};
	drawWeight("Default Weight", u8"默认权重", m_Asset.defaultWeight);
	const std::string currentModel = m_Asset.previewSkeletonPathHint.empty()
		? m_Asset.previewSkeletonGuid : std::filesystem::u8path(m_Asset.previewSkeletonPathHint).filename().u8string();
	if (const VansEditorWidgets::VansPropertyCombo combo{
		"Preview Skeleton", currentModel.empty() ? u8"选择模型…" : currentModel.c_str(), 0, u8"预览骨架"}; combo)
	{
		for (const auto& model : m_AssetAPI->QueryAssets({ Vans::EditorAPI::AssetType::Model, false,
			Vans::EditorAPI::AssetQueryCapability::SkeletalModel }))
		{
			const bool selected = model.guid == m_Asset.previewSkeletonGuid;
			if (ImGui::Selectable(model.relativePath.c_str(), selected))
			{
				m_Asset.previewSkeletonGuid = model.guid;
				m_Asset.previewSkeletonPathHint = model.relativePath;
				RefreshSkeleton();
				m_WorkingDirty = true;
			}
			if (selected) ImGui::SetItemDefaultFocus();
		}
	}
	if (!m_Asset.previewSkeletonGuid.empty())
	{
		if (ImGui::BeginItemTooltip())
		{
			ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
			ImGui::TextUnformatted(m_Asset.previewSkeletonPathHint.c_str());
			ImGui::PopTextWrapPos();
			ImGui::EndTooltip();
		}
		if (ImGui::SmallButton(u8"清除预览骨架###Clear##Skeleton"))
		{
			m_Asset.previewSkeletonGuid.clear();
			m_Asset.previewSkeletonPathHint.clear();
			RefreshSkeleton();
			m_WorkingDirty = true;
		}
	}

	VansEditorWidgets::GroupHeader(u8"模板");
	const std::pair<const char*, const char*> templates[] = {
		{ "Upper Body", u8"上半身###Upper Body" }, { "Lower Body", u8"下半身###Lower Body" },
		{ "Left Arm", u8"左臂###Left Arm" }, { "Right Arm", u8"右臂###Right Arm" },
		{ "Left Hand", u8"左手###Left Hand" }, { "Right Hand", u8"右手###Right Hand" }
	};
	for (const auto& [name, label] : templates)
	{
		if (name != templates[0].first)
			VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f);
		if (ImGui::SmallButton(label)) ApplyTemplate(name);
	}

	VansEditorWidgets::GroupHeader(u8"骨骼分支规则");
	if (ImGui::Button(u8"+ 包含###+ Include")) AddRule(VansBoneMaskRuleMode::Include);
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"+ 排除").x + ImGui::GetStyle().FramePadding.x * 2.0f);
	if (ImGui::Button(u8"+ 排除###+ Exclude")) AddRule(VansBoneMaskRuleMode::Exclude);
	for (int index = 0; index < static_cast<int>(m_Asset.branchRules.size()); ++index)
	{
		const auto& rule = m_Asset.branchRules[index];
		const std::string label = std::string(RuleModeName(rule.mode)) + "  " + rule.rootBone + "##" + rule.id;
		if (ImGui::Selectable(label.c_str(), m_SelectedRule == index)) m_SelectedRule = index;
	}
	if (m_SelectedRule >= 0 && m_SelectedRule < static_cast<int>(m_Asset.branchRules.size()))
	{
		VansEditorWidgets::GroupHeader(u8"所选规则");
		auto& rule = m_Asset.branchRules[m_SelectedRule];
		int mode = rule.mode == VansBoneMaskRuleMode::Include ? 0 : 1;
		if (VansEditorWidgets::CompactPropertyRow(u8"模式", [&]
			{ return ImGui::Combo("Mode", &mode, u8"包含\0排除\0"); }))
		{
			rule.mode = mode == 0 ? VansBoneMaskRuleMode::Include : VansBoneMaskRuleMode::Exclude;
			MarkEdited();
		}
		if (EditString("Root Bone", u8"根骨骼", rule.rootBone)) MarkEdited();
		if (!m_SelectedBones.empty())
		{
			const auto index = *std::min_element(m_SelectedBones.begin(), m_SelectedBones.end());
			const auto& key = m_Skeleton.bones[index].authoringKey;
			if (!key.empty() && ImGui::SmallButton(u8"使用所选骨骼###Use Selection") && rule.rootBone != key)
			{
				rule.rootBone = key;
				MarkEdited();
			}
		}
		if (ImGui::Checkbox(u8"包含后代###Include Descendants", &rule.includeDescendants)) MarkEdited();
		if (VansEditorWidgets::CompactPropertyRow(u8"最大深度", [&]
			{ return ImGui::InputInt("Max Depth (-1 = all)", &rule.maxDepth); }))
		{
			rule.maxDepth = std::max(rule.maxDepth, -1);
			MarkEdited();
		}
		ImGui::SetItemTooltip(u8"-1 表示所有后代。");
		const bool excludes = rule.mode == VansBoneMaskRuleMode::Exclude;
		drawWeight("Root Weight", excludes ? u8"起始排除强度" : u8"起始权重", rule.rootWeight);
		drawWeight("End Weight", excludes ? u8"结束排除强度" : u8"结束权重", rule.endWeight);
		int falloff = static_cast<int>(rule.falloff);
		if (VansEditorWidgets::CompactPropertyRow(u8"衰减", [&]
			{ return ImGui::Combo("Falloff", &falloff, u8"恒定\0线性\0平滑\0"); }))
		{
			rule.falloff = static_cast<VansBoneMaskFalloff>(falloff);
			MarkEdited();
		}
		if (ImGui::Button(u8"上移###Move Up") && m_SelectedRule > 0)
		{
			std::swap(m_Asset.branchRules[m_SelectedRule], m_Asset.branchRules[m_SelectedRule - 1]);
			--m_SelectedRule;
			MarkEdited();
		}
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"下移").x + ImGui::GetStyle().FramePadding.x * 2.0f);
		if (ImGui::Button(u8"下移###Move Down") && m_SelectedRule + 1 < static_cast<int>(m_Asset.branchRules.size()))
		{
			std::swap(m_Asset.branchRules[m_SelectedRule], m_Asset.branchRules[m_SelectedRule + 1]);
			++m_SelectedRule;
			MarkEdited();
		}
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"移除规则").x + ImGui::GetStyle().FramePadding.x * 2.0f);
		if (ImGui::Button(u8"移除规则###Delete Rule"))
		{
			m_Asset.branchRules.erase(m_Asset.branchRules.begin() + m_SelectedRule);
			m_SelectedRule = std::min(m_SelectedRule, static_cast<int>(m_Asset.branchRules.size()) - 1);
			MarkEdited();
		}
	}

	VansEditorWidgets::GroupHeader(u8"骨骼权重覆盖");
	if (m_SelectedBones.empty())
		ImGui::TextWrapped(u8"选择骨骼后可编辑权重，按住 Ctrl 可多选。");
	else
	{
		const auto first = *std::min_element(m_SelectedBones.begin(), m_SelectedBones.end());
		float value = first < static_cast<int>(m_Compiled.weights.size()) ? m_Compiled.weights[first] : 1.0f;
		const auto& firstBone = m_Skeleton.bones[first];
		if (const auto found = FindBoneOverride(m_Asset.explicitWeights, firstBone); found != m_Asset.explicitWeights.end())
			value = found->second;
		const bool identifiable = std::all_of(m_SelectedBones.begin(), m_SelectedBones.end(),
			[&](int index) { return !m_Skeleton.bones[index].authoringKey.empty(); });
		ImGui::BeginDisabled(!identifiable);
		if (VansEditorWidgets::CompactPropertyRow(u8"所选权重", [&]
			{ return ImGui::SliderFloat("Selected Weight", &value, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp); }))
		{
			for (int index : m_SelectedBones)
				SetBoneOverride(m_Asset.explicitWeights, m_Skeleton.bones[index], value);
			MarkEdited();
		}

		const auto getChannels = [&](int index)
		{
			return index < static_cast<int>(m_Compiled.channelWeights.size())
				? m_Compiled.channelWeights[index] : std::array<float, 3>{ 1.0f, 1.0f, 1.0f };
		};
		const auto original = getChannels(first);
		auto channels = original;
		if (VansEditorWidgets::CompactPropertyRow(u8"位移 / 旋转 / 缩放", [&]
			{ return ImGui::SliderFloat3("Translation / Rotation / Scale", channels.data(), 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp); }))
		{
			for (int index : m_SelectedBones)
			{
				auto weights = getChannels(index);
				for (std::size_t channel = 0; channel < weights.size(); ++channel)
					if (channels[channel] != original[channel])
						weights[channel] = channels[channel];
				SetBoneOverride(m_Asset.explicitChannelWeights, m_Skeleton.bones[index], weights);
			}
			MarkEdited();
		}
		if (ImGui::Button(u8"清除通道权重###Clear Channel Weights"))
		{
			bool removed = false;
			for (int index : m_SelectedBones)
				removed |= ClearBoneOverride(m_Asset.explicitChannelWeights, m_Skeleton.bones[index]);
			if (removed) MarkEdited();
		}
		if (ImGui::Button(u8"清除骨骼权重###Clear Explicit Weight"))
		{
			bool removed = false;
			for (int index : m_SelectedBones)
				removed |= ClearBoneOverride(m_Asset.explicitWeights, m_Skeleton.bones[index]);
			if (removed) MarkEdited();
		}
		ImGui::EndDisabled();
	}
}

void VansBoneMaskEditorWindow::DrawDiagnostics()
{
	VansEditorWidgets::GroupHeader(u8"编译诊断");
	if (!m_LastError.empty())
	{
		ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Error));
		ImGui::TextWrapped("%s", m_LastError.c_str());
		ImGui::PopStyleColor();
	}
	if (!m_Skeleton.available)
	{
		if (!m_Skeleton.error.empty())
			ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error), "%s", m_Skeleton.error.c_str());
		else
			ImGui::TextDisabled(u8"选择预览骨架后可编译权重。");
		return;
	}
	ImGui::TextWrapped(u8"骨骼 %zu   有权重 %zu   根权重 %.3f",
		m_Compiled.weights.size(), m_Compiled.activeBones.size(), m_Compiled.rootWeight);
	if (m_Compiled.allZero)
		ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Warning), "Warning: the compiled mask is all zero.");
	if (m_Compiled.rootWeight > 0.0001f)
		ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Warning),
			"Root is weighted; Layers using Ignore Root Motion should verify this intentionally.");
	for (const auto& diagnostic : m_Compiled.diagnostics)
	{
		const ImVec4 color = diagnostic.severity == VansBoneMaskDiagnosticSeverity::Error
			? VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Error) : VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Warning);
		ImGui::PushStyleColor(ImGuiCol_Text, color);
		ImGui::TextWrapped("%s%s%s",
			diagnostic.ruleId.empty() ? "" : "[",
			diagnostic.ruleId.empty() ? "" : diagnostic.ruleId.c_str(),
			diagnostic.ruleId.empty() ? diagnostic.message.c_str() : ("] " + diagnostic.message).c_str());
		ImGui::PopStyleColor();
	}
}

void VansBoneMaskEditorWindow::DrawToolbar(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	const bool canUndo = m_WorkingDirty ||
		(m_Document && Vans::VansAssetDocumentEditService::CanUndo(m_Document->sourceDocument));
	const bool canRedo = !m_WorkingDirty && m_Document &&
		Vans::VansAssetDocumentEditService::CanRedo(m_Document->sourceDocument);
	if (VansEditorWidgets::PrimaryButton(u8"保存###Save")) Save(editorAPI);
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"撤销").x + ImGui::GetStyle().FramePadding.x * 2);
	ImGui::BeginDisabled(!canUndo);
	if (VansEditorWidgets::HistoryButton("Undo", u8"撤销")) Undo();
	ImGui::EndDisabled();
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"重做").x + ImGui::GetStyle().FramePadding.x * 2);
	ImGui::BeginDisabled(!canRedo);
	if (VansEditorWidgets::HistoryButton("Redo", u8"重做")) Redo();
	ImGui::EndDisabled();
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"编译").x + ImGui::GetStyle().FramePadding.x * 2);
	if (ImGui::Button(u8"编译###Compile"))
	{
		if (m_Skeleton.available) Recompile();
		else RefreshSkeleton();
	}
	const bool dirty = m_WorkingDirty || (m_Document && m_Document->IsDirty());
	const char* state = dirty ? u8"未保存" : u8"已保存";
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(state).x);
	VansEditorWidgets::StatusLabel(state, dirty ? VansEditorColor::Warning : VansEditorColor::Success);
}

void VansBoneMaskEditorWindow::DrawWorkspace()
{
	const float em = ImGui::GetFontSize();
	const auto available = ImGui::GetContentRegionAvail();
	const float splitMinimum = std::max(em * 54.0f, VansEditorTheme::Metrics().documentMinimumSize[0] + em * 4.0f);
	const float diagnosticsHeight = ImGui::GetTextLineHeightWithSpacing() * 5.0f;
	const auto drawTree = [&] { ImGui::BeginChild("BoneMaskTree"); DrawSkeletonTree(); ImGui::EndChild(); };
	const auto drawPreview = [&] { ImGui::BeginChild("BoneMaskPreview"); DrawSkeletonPreview(); ImGui::EndChild(); };
	const auto drawRules = [&] { ImGui::BeginChild("BoneMaskRules"); DrawRulesPanel(); ImGui::EndChild(); };
	if (ImGui::BeginChild("BoneMaskContent", ImVec2(0.0f, std::max(1.0f, available.y - diagnosticsHeight))))
	{
		if (available.x >= splitMinimum)
		{
			if (ImGui::BeginTable("BoneMaskWorkspace", 3, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV))
			{
				ImGui::TableSetupColumn("Tree", ImGuiTableColumnFlags_WidthFixed, em * 15.0f);
				ImGui::TableSetupColumn("Preview", ImGuiTableColumnFlags_WidthStretch);
				ImGui::TableSetupColumn("Rules", ImGuiTableColumnFlags_WidthFixed, em * 21.0f);
				ImGui::TableNextColumn();
				drawTree();
				ImGui::TableNextColumn();
				drawPreview();
				ImGui::TableNextColumn();
				drawRules();
				ImGui::EndTable();
			}
		}
		else if (ImGui::BeginTabBar("BoneMaskSections"))
		{
			if (ImGui::BeginTabItem(u8"骨骼###Tree")) { drawTree(); ImGui::EndTabItem(); }
			if (ImGui::BeginTabItem(u8"预览###Preview")) { drawPreview(); ImGui::EndTabItem(); }
			if (ImGui::BeginTabItem(u8"规则与权重###Rules")) { drawRules(); ImGui::EndTabItem(); }
			ImGui::EndTabBar();
		}
	}
	ImGui::EndChild();
	if (ImGui::BeginChild("BoneMaskDiagnostics"))
		DrawDiagnostics();
	ImGui::EndChild();
}

void VansBoneMaskEditorWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	if (!m_IsOpen)
		return;
	m_AnimationAPI = &editorAPI;
	m_AssetAPI = &editorAPI;
	if (m_NeedsDecode && !DecodeDocument())
	{
		m_IsOpen = false;
		return;
	}
	if (!m_Asset.previewSkeletonGuid.empty() && m_Skeleton.assetGuid != m_Asset.previewSkeletonGuid)
		RefreshSkeleton();
	if (m_Document && !m_WorkingDirty
		&& m_DocumentStateId != m_Document->sourceDocument.CurrentStateId())
		DecodeDocument();

	VansEditorWidgets::PrepareDocumentWindow();
	bool open = true;
	const bool visible = ImGui::Begin((u8"骨骼遮罩 - " + m_Asset.name + "###BoneMaskEditor").c_str(), &open,
		ImGuiWindowFlags_MenuBar);
	if (!open)
		Close();
	if (visible && m_IsOpen)
	{
		if (ImGui::BeginMenuBar())
		{
			if (ImGui::BeginMenu(u8"文件###File"))
			{
				if (ImGui::MenuItem(u8"保存###Save", "Ctrl+S")) Save(editorAPI);
				if (ImGui::MenuItem(u8"关闭###Close")) Close();
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(u8"编辑###Edit"))
			{
				if (ImGui::MenuItem(u8"撤销###Undo", "Ctrl+Z", false, m_WorkingDirty ||
					(m_Document && Vans::VansAssetDocumentEditService::CanUndo(m_Document->sourceDocument)))) Undo();
				if (ImGui::MenuItem(u8"重做###Redo", "Ctrl+Y", false,
					!m_WorkingDirty && m_Document && Vans::VansAssetDocumentEditService::CanRedo(m_Document->sourceDocument))) Redo();
				ImGui::EndMenu();
			}
			ImGui::EndMenuBar();
		}
		if (static_cast<Vans::EditorAPI::IPlayModeEditorAPI&>(editorAPI).GetPlayState() ==
			Vans::EditorAPI::EnginePlayState::Edit)
		{
			const auto commands = VansEditorShellCommandController::PollAuthoringShortcuts(ImGuiInputFlags_RouteFocused);
			if (commands.save) Save(editorAPI);
			else if (commands.undo) Undo();
			else if (commands.redo) Redo();
		}
		if (m_IsOpen)
		{
			if (HasDocumentConflict())
			{
				ImGui::TextWrapped(u8"共享骨骼遮罩已有新修改，当前草稿已保留。");
				if (ImGui::Button(u8"丢弃草稿并重载###Discard Draft and Reload") && DecodeDocument()) m_LastError.clear();
			}
			const bool conflict = HasDocumentConflict();
			ImGui::BeginDisabled(conflict);
			DrawToolbar(editorAPI);
			VansEditorWidgets::TaskSpacing();
			DrawWorkspace();
			ImGui::EndDisabled();
		}
	}

	const char* closePrompt = u8"骨骼遮罩有未保存修改###Unsaved Bone Mask";
	if (m_CloseRequested)
		ImGui::OpenPopup(closePrompt);
	VansEditorWidgets::PrepareCompactPopup(true);
	if (ImGui::BeginPopupModal(closePrompt, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
	{
		if (!m_LastError.empty())
			ImGui::TextWrapped("%s", m_LastError.c_str());
		if (ImGui::Button(u8"保存并关闭###Save and Close"))
		{
			if (Save(editorAPI))
			{
				m_WorkingDirty = false;
				m_Document.reset();
				Close();
				ImGui::CloseCurrentPopup();
			}
		}
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"丢弃").x + ImGui::GetStyle().FramePadding.x * 2);
		if (ImGui::Button(u8"丢弃###Discard"))
		{
			const auto result = m_Document && !HasDocumentConflict()
				? Vans::VansAssetDocumentEditService::RevertToSaved(m_Document->sourceDocument)
				: Vans::AssetDocumentEditResult{ true, {} };
			if (result)
			{
				m_WorkingDirty = false;
				m_Document.reset();
				Close();
				ImGui::CloseCurrentPopup();
			}
			else
				m_LastError = result.message;
		}
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"取消").x + ImGui::GetStyle().FramePadding.x * 2);
		if (ImGui::Button(u8"取消###Cancel"))
		{
			m_CloseRequested = false;
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
	ImGui::End();
	if (!m_CloseRequested && m_WorkingDirty && !HasDocumentConflict() && !ImGui::IsAnyItemActive())
		CommitDocument();
}
}
