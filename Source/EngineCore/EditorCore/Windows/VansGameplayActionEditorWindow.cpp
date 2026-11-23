#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "../VansEditorConfiguration.h"
#include "../VansEditorWindow.h"
#include "VansGameplayActionEditorWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../../EngineAPILayer/Public/IAssetEditorAPI.h"
#include "../../EngineAPILayer/Public/IGAFEditorAPI.h"

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <optional>
#include <unordered_set>

namespace VansGraphics
{
namespace
{
void HelpMarker(const char* text)
{
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", text);
}

bool PickerMatches(std::string_view name, std::string_view search)
{
	return search.empty() || std::search(name.begin(), name.end(), search.begin(), search.end(),
		[](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); }) != name.end();
}

bool BeginPropertyPicker(const char* popup)
{
	if (!ImGui::IsPopupOpen(popup)) return false;
	const auto* viewport = ImGui::GetWindowViewport();
	const auto bottom = ImGui::GetItemRectMax();
	const auto top = ImGui::GetItemRectMin();
	const float preferredHeight = ImGui::GetFontSize() * 16.0f;
	const float roomAbove = top.y - viewport->WorkPos.y;
	const float roomBelow = viewport->WorkPos.y + viewport->WorkSize.y - bottom.y;
	const bool openAbove = roomBelow < preferredHeight && roomAbove > roomBelow;
	const float width = (std::min)(viewport->WorkSize.x, ImGui::GetFontSize() * 20.0f);
	const float maxHeight = (std::min)(preferredHeight, (std::max)(ImGui::GetFrameHeight(), openAbove ? roomAbove : roomBelow));
	const float right = (std::max)(viewport->WorkPos.x + width, bottom.x);
	ImGui::SetNextWindowPos(ImVec2(right, openAbove ? top.y : bottom.y), ImGuiCond_Appearing,
		ImVec2(1.0f, openAbove ? 1.0f : 0.0f));
	ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, maxHeight));
	return ImGui::BeginPopup(popup);
}

std::vector<std::string_view> GraphNodeCategories(
	const std::vector<Vans::EditorAPI::GAFGraphNodeTypeSnapshot>& nodes)
{
	std::vector<std::string_view> categories;
	for (const auto& node : nodes)
		if (std::find(categories.begin(), categories.end(), node.category) == categories.end())
			categories.push_back(node.category);
	return categories;
}

ImVec4 DiagnosticColor(Vans::EditorAPI::GAFEditorDiagnosticSeverity severity)
{
	switch (severity)
	{
	case Vans::EditorAPI::GAFEditorDiagnosticSeverity::Warning:
		return VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Warning);
	case Vans::EditorAPI::GAFEditorDiagnosticSeverity::Error:
	case Vans::EditorAPI::GAFEditorDiagnosticSeverity::Fatal:
		return VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Error);
	default:
		return VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Info);
	}
}

const char* ChangeLabel(Vans::EditorAPI::GAFSemanticChangeKind kind)
{
	switch (kind)
	{
	case Vans::EditorAPI::GAFSemanticChangeKind::Added: return "Added";
	case Vans::EditorAPI::GAFSemanticChangeKind::Removed: return "Removed";
	default: return "Modified";
	}
}
}

void VansGameplayActionEditorWindow::Open(const std::string& sourcePath)
{
	m_FocusRequested = true;
	if (m_IsOpen)
	{
		if (m_Path != sourcePath)
		{
			m_PendingOpenPath = sourcePath;
			m_CloseRequested = true;
		}
		return;
	}
	m_Path = sourcePath;
	VansEditorWindow::SetGAFDebuggerAuthoringSource(m_Path);
	m_IsOpen = true;
	m_NeedsRefresh = true;
	m_CloseRequested = false;
	m_SelectGraphOnOpen = true;
	m_LastError.clear();
	m_BaselineCanonicalJson.clear();
	m_Diff = {};
	m_ArraySelection.clear();
	m_GraphCatalog.clear();
	m_SelectedGraphNode.clear();
	m_GraphDragPositions.clear();
	ResetGraphView();
	m_GraphSearch[0] = '\0';
	m_GraphConnectOutput.clear();
	m_GraphConnectTarget.clear();
}

void VansGameplayActionEditorWindow::Close()
{
	m_IsOpen = false;
	m_NeedsRefresh = false;
	m_CloseRequested = false;
	m_FocusRequested = false;
	m_StructuredEditorOpen = false;
	m_GraphPropertyEditorOpen = false;
	m_PendingOpenPath.clear();
	m_Path.clear();
	m_Document = {};
	m_Diff = {};
	m_GraphCatalog.clear();
	m_TagCatalog.clear();
	m_SelectedGraphNode.clear();
	m_GraphDragPositions.clear();
}

void VansGameplayActionEditorWindow::Refresh(Vans::EditorAPI::IGAFEditorAPI& editorAPI)
{
	m_Document = editorAPI.OpenGAFAsset(m_Path);
	m_NeedsRefresh = false;
	if (!m_Document.success)
	{
		m_LastError = m_Document.message;
		return;
	}
	if (m_Document.graph.available)
		m_GraphCatalog = editorAPI.GetGAFGraphNodeCatalog();
	m_TagCatalog = editorAPI.GetGAFTagCatalog();
	if (m_BaselineCanonicalJson.empty()) m_BaselineCanonicalJson = m_Document.canonicalJson;
	m_Diff = {};
}

void VansGameplayActionEditorWindow::ApplyOperation(
	const Vans::EditorAPI::GAFEditorOperationResult& result)
{
	if (result.document.success)
	{
		m_Document = result.document;
		m_Diff = {};
	}
	m_LastError = result.success ? std::string() : result.message;
}

void VansGameplayActionEditorWindow::SetField(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI,
	const std::string& path,
	Vans::EditorAPI::GAFEditorValue value)
{
	Vans::EditorAPI::GAFEditorFieldEditRequest request;
	request.sourcePath = m_Path;
	request.fieldPath = path;
	request.value = std::move(value);
	ApplyOperation(editorAPI.SetGAFAssetField(request));
}

bool VansGameplayActionEditorWindow::Save(Vans::EditorAPI::IGAFEditorAPI& editorAPI)
{
	const auto result = editorAPI.SaveGAFAsset(m_Path);
	ApplyOperation(result);
	if (result.success) m_BaselineCanonicalJson = m_Document.canonicalJson;
	return result.success;
}

void VansGameplayActionEditorWindow::CompleteClose()
{
	const std::string next = std::move(m_PendingOpenPath);
	Close();
	if (!next.empty()) Open(next);
}

void VansGameplayActionEditorWindow::ResetGraphView()
{
	m_GraphPanX = m_GraphPanY = 30.0f;
	m_GraphZoom = 1.0f;
}

void VansGameplayActionEditorWindow::DrawMenuBar(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI)
{
	if (!ImGui::BeginMenuBar()) return;
	if (VansEditorWidgets::BeginMenu("File", u8"文件"))
	{
		if (VansEditorWidgets::MenuItem("Save", u8"保存", nullptr, false, m_Document.dirty))
			Save(editorAPI);
		if (VansEditorWidgets::MenuItem("Revert", u8"还原", nullptr, false, m_Document.dirty))
			ApplyOperation(editorAPI.RevertGAFAsset(m_Path));
		if (VansEditorWidgets::MenuItem("Close", u8"关闭")) m_CloseRequested = true;
		ImGui::EndMenu();
	}
	if (VansEditorWidgets::BeginMenu("Edit", u8"编辑"))
	{
		if (VansEditorWidgets::MenuItem("Undo", u8"撤销", nullptr, false, m_Document.canUndo))
			ApplyOperation(editorAPI.UndoGAFAsset(m_Path));
		if (VansEditorWidgets::MenuItem("Redo", u8"重做", nullptr, false, m_Document.canRedo))
			ApplyOperation(editorAPI.RedoGAFAsset(m_Path));
		ImGui::EndMenu();
	}
	if (m_Document.graph.available && VansEditorWidgets::BeginMenu("Graph", u8"图表"))
	{
		if (VansEditorWidgets::MenuItem("Reset View", u8"重置视图")) ResetGraphView();
		if (VansEditorWidgets::BeginMenu("Add Node", u8"添加节点"))
		{
			for (const auto& category : GraphNodeCategories(m_GraphCatalog))
			{
				if (!ImGui::BeginMenu(category.data())) continue;
				for (const auto& node : m_GraphCatalog)
					if (node.category == category &&
						ImGui::MenuItem(node.displayName.c_str(), nullptr, false, node.allowed))
						AddGraphNode(editorAPI, node.type);
				ImGui::EndMenu();
			}
			ImGui::EndMenu();
		}
		ImGui::EndMenu();
	}
	ImGui::EndMenuBar();
}

void VansGameplayActionEditorWindow::DrawToolbar(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI)
{
	ImGui::BeginDisabled(!m_Document.dirty);
	if (VansEditorWidgets::IconButton("Save", u8"保存", VansEditorIcon::Save))
		Save(editorAPI);
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(!m_Document.canUndo);
	if (VansEditorWidgets::IconButton("<-", u8"撤销", VansEditorIcon::Undo)) ApplyOperation(editorAPI.UndoGAFAsset(m_Path));
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(!m_Document.canRedo);
	if (VansEditorWidgets::IconButton("->", u8"重做", VansEditorIcon::Redo)) ApplyOperation(editorAPI.RedoGAFAsset(m_Path));
	ImGui::EndDisabled();
	ImGui::SameLine();
	if (VansEditorWidgets::IconButton("Refresh", u8"刷新", VansEditorIcon::Refresh)) Refresh(editorAPI);
	ImGui::SameLine();
	if (m_Document.assetType == Vans::EditorAPI::AssetType::GAFEditorLayout)
	{
		const bool invalid = std::any_of(m_Document.diagnostics.begin(), m_Document.diagnostics.end(),
			[](const auto& diagnostic)
			{
				using Severity = Vans::EditorAPI::GAFEditorDiagnosticSeverity;
				return diagnostic.severity == Severity::Error || diagnostic.severity == Severity::Fatal;
			});
		ImGui::TextColored(VansEditorTheme::Color(invalid ? VansEditorColor::Error : VansEditorColor::Muted),
			"%s", invalid ? u8"布局校验失败" : u8"仅编辑器");
	}
	else
	{
		const auto color = m_Document.cookable ? VansEditorColor::Success : VansEditorColor::Error;
		ImGui::TextColored(VansEditorTheme::Color(color), "%s", m_Document.cookable ? u8"可 Cook" : u8"Cook 受阻");
		if (m_Document.cookable)
		{
			ImGui::SameLine();
			ImGui::TextDisabled("Hash %016llx", static_cast<unsigned long long>(m_Document.contentHash));
		}
	}
}

void VansGameplayActionEditorWindow::DrawDiagnostics() const
{
	if (m_Document.diagnostics.empty())
	{
		ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Success), u8"当前文档无校验问题");
		return;
	}
	if (!ImGui::BeginTable("##gaf-diagnostics", 4, ImGuiTableFlags_Resizable |
		ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) return;
	ImGui::TableSetupColumn(u8"级别", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4);
	ImGui::TableSetupColumn(u8"代码", ImGuiTableColumnFlags_WidthStretch, 1);
	ImGui::TableSetupColumn(u8"字段", ImGuiTableColumnFlags_WidthStretch, 1);
	ImGui::TableSetupColumn(u8"消息", ImGuiTableColumnFlags_WidthStretch, 3);
	ImGui::TableHeadersRow();
	for (const auto& diagnostic : m_Document.diagnostics)
	{
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		using Severity = Vans::EditorAPI::GAFEditorDiagnosticSeverity;
		ImGui::TextColored(DiagnosticColor(diagnostic.severity), "%s", diagnostic.severity == Severity::Warning ? u8"警告" :
			diagnostic.severity == Severity::Error ? u8"错误" : diagnostic.severity == Severity::Fatal ? u8"致命" : u8"信息");
		ImGui::TableSetColumnIndex(1);
		ImGui::TextColored(DiagnosticColor(diagnostic.severity), "%s", diagnostic.code.c_str());
		ImGui::TableSetColumnIndex(2);
		ImGui::TextWrapped("%s", diagnostic.fieldPath.c_str());
		ImGui::TableSetColumnIndex(3);
		ImGui::TextWrapped("%s", diagnostic.message.c_str());
	}
	ImGui::EndTable();
}

void VansGameplayActionEditorWindow::DrawOverview()
{
	if (ImGui::BeginTable("##gaf-overview", 2, ImGuiTableFlags_SizingStretchProp))
	{
		const auto row = [](const char* name, const std::string& value)
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0); ImGui::TextDisabled("%s", name);
			ImGui::TableSetColumnIndex(1); ImGui::TextWrapped("%s", value.c_str());
		};
		row("Asset", m_Document.assetKind);
		row("Path", m_Document.sourcePath);
		row("State", m_Document.dirty ? "Modified" : "Saved");
		ImGui::EndTable();
	}
	VansEditorWidgets::GroupHeader("Dependencies");
	if (m_Document.dependencies.empty()) ImGui::TextDisabled("None");
	for (const std::string& dependency : m_Document.dependencies)
		ImGui::BulletText("%s", dependency.c_str());
	VansEditorWidgets::GroupHeader("Diagnostics");
	DrawDiagnostics();
}

void VansGameplayActionEditorWindow::OpenStructuredEditor(
	const Vans::EditorAPI::GAFEditorFieldSnapshot& field)
{
	m_StructuredPath = field.path;
	using Kind = Vans::EditorAPI::GAFEditorPropertyKind;
	using ValueKind = Vans::EditorAPI::GAFEditorValueKind;
	m_StructuredKind = field.kind == Kind::Payload ? ValueKind::Json :
		field.kind == Kind::Map ? ValueKind::Object : field.value.kind;
	const std::size_t capacity = (std::max<std::size_t>)(65536, field.value.canonicalJson.size() + 1024);
	m_StructuredBuffer.assign(capacity, '\0');
	std::memcpy(m_StructuredBuffer.data(), field.value.canonicalJson.data(),
		(std::min)(field.value.canonicalJson.size(), capacity - 1));
	m_StructuredEditorOpen = true;
}

void VansGameplayActionEditorWindow::DrawMap(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI,
	const Vans::EditorAPI::GAFEditorFieldSnapshot& field)
{
	using Json = nlohmann::ordered_json;
	using ValueKind = Vans::EditorAPI::GAFEditorValueKind;
	const bool sources = !field.enumValues.empty();
	ImGui::Text("%zu fields", field.children.size());
	ImGui::SameLine();
	ImGui::BeginDisabled(field.value.kind != ValueKind::Object);
	if (ImGui::SmallButton("+"))
	{
		m_MapKeyDraft.clear();
		m_MapValueType = 0;
		ImGui::OpenPopup("Add field");
	}
	HelpMarker("Add field");

	const auto write = [&](const Json& object)
	{
		Vans::EditorAPI::GAFEditorValue edited;
		edited.kind = ValueKind::Object;
		edited.canonicalJson = object.dump();
		SetField(editorAPI, field.path, std::move(edited));
	};

	if (BeginPropertyPicker("Add field"))
	{
		auto object = Json::parse(field.value.canonicalJson, nullptr, false);
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputTextWithHint("##field-name", "Field name", &m_MapKeyDraft);
		static constexpr const char* valueTypes[]{"Text", "Boolean", "Integer", "Number", "Object", "Array", "Null"};
		const auto option = [&](std::size_t index)
		{
			return sources ? field.enumValues[index].c_str() : valueTypes[index];
		};
		const std::string caption = std::string(sources ? "Source: " : "Type: ") +
			option(m_MapValueType) + "###initial-type";
		if (ImGui::Button(caption.c_str(), ImVec2(-1.0f, 0.0f)))
			ImGui::OpenPopup("Field options");
		if (BeginPropertyPicker("Field options"))
		{
			const std::size_t count = sources ? field.enumValues.size() : std::size(valueTypes);
			for (std::size_t index = 0; index < count; ++index)
				if (ImGui::Selectable(option(index), index == static_cast<std::size_t>(m_MapValueType)))
				{
					m_MapValueType = static_cast<int>(index);
					ImGui::CloseCurrentPopup();
				}
			ImGui::EndPopup();
		}
		const bool duplicate = object.contains(m_MapKeyDraft);
		if (duplicate) ImGui::TextDisabled("A field with this name already exists.");
		ImGui::BeginDisabled(!object.is_object() || m_MapKeyDraft.empty() || duplicate);
		if (ImGui::Button("Add"))
		{
			Json initial;
			if (sources)
				initial = field.enumValues[m_MapValueType];
			else
			{
				switch (m_MapValueType)
				{
				case 0: initial = ""; break;
				case 1: initial = false; break;
				case 2: initial = 0; break;
				case 3: initial = 0.0; break;
				case 4: initial = Json::object(); break;
				case 5: initial = Json::array(); break;
				default: break;
				}
			}
			object[m_MapKeyDraft] = std::move(initial);
			write(object);
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndDisabled();
		ImGui::EndPopup();
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("...")) ImGui::OpenPopup("Map actions");
	HelpMarker("Map actions");
	ImGui::EndDisabled();
	if (ImGui::BeginPopup("Map actions"))
	{
		if (ImGui::BeginMenu("Remove Field", !field.children.empty()))
		{
			for (const auto& entry : field.children)
				if (ImGui::MenuItem(entry.displayName.c_str()))
				{
					auto object = Json::parse(field.value.canonicalJson, nullptr, false);
					if (object.is_object() && object.erase(entry.displayName) != 0)
						write(object);
				}
			ImGui::EndMenu();
		}
		if (ImGui::MenuItem("Edit JSON")) OpenStructuredEditor(field);
		ImGui::EndPopup();
	}
	else if (field.value.kind != ValueKind::Object)
	{
		ImGui::SameLine();
		if (ImGui::SmallButton("Edit JSON")) OpenStructuredEditor(field);
	}
}

void VansGameplayActionEditorWindow::DrawProperty(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI,
	Vans::EditorAPI::IAssetEditorAPI& assetAPI,
	const Vans::EditorAPI::GAFEditorFieldSnapshot& field,
	unsigned depth)
{
	if (!field.visible) return;
	using Kind = Vans::EditorAPI::GAFEditorPropertyKind;
	const bool combinedValue = field.kind == Kind::Vec2 || field.kind == Kind::Vec3 ||
		field.kind == Kind::Vec4 || field.kind == Kind::Quaternion || field.kind == Kind::Color;
	ImGui::PushID(field.path.c_str());
	ImGui::TableNextRow();
	ImGui::TableSetColumnIndex(0);
	const float inset = (std::min)(depth * ImGui::GetFontSize() * 0.55f, ImGui::GetContentRegionAvail().x * 0.25f);
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + inset);
	ImGui::AlignTextToFramePadding();
	bool expanded = false;
	if (!field.children.empty() && !combinedValue)
		expanded = ImGui::TreeNodeEx("##field", ImGuiTreeNodeFlags_DefaultOpen |
			ImGuiTreeNodeFlags_NoTreePushOnOpen, "%s", field.displayName.c_str());
	else
		ImGui::TextUnformatted(field.displayName.c_str());
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
		ImGui::SetTooltip("%s", field.description.empty() ? field.displayName.c_str() : field.description.c_str());
	if (field.required)
	{
		ImGui::SameLine();
		ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error), "*");
	}
	if (!field.diagnostics.empty())
	{
		ImGui::SameLine();
		ImGui::TextColored(DiagnosticColor(field.diagnostics.front().severity), "!");
		HelpMarker(field.diagnostics.front().message.c_str());
	}
	ImGui::TableSetColumnIndex(1);
	const bool picker = field.kind == Kind::Tag || field.kind == Kind::AssetReference ||
		(field.kind == Kind::String && !field.enumValues.empty());
	ImGui::SetNextItemWidth(picker && !field.isArrayElement ? -66.0f : -34.0f);
	ImGui::BeginDisabled(!field.enabled);
	switch (field.kind)
	{
	case Vans::EditorAPI::GAFEditorPropertyKind::Bool:
	{
		bool value = field.value.boolValue;
		if (ImGui::Checkbox("##value", &value))
		{
			auto edited = field.value;
			edited.kind = Vans::EditorAPI::GAFEditorValueKind::Bool;
			edited.boolValue = value;
			SetField(editorAPI, field.path, std::move(edited));
		}
		break;
	}
	case Vans::EditorAPI::GAFEditorPropertyKind::Int:
	{
		std::int64_t value = field.value.intValue;
		if (ImGui::InputScalar("##value", ImGuiDataType_S64, &value, nullptr, nullptr, nullptr,
			ImGuiInputTextFlags_EnterReturnsTrue))
		{
			if (field.hasMinimum) value = (std::max)(value, static_cast<std::int64_t>(field.minimum));
			if (field.hasMaximum) value = (std::min)(value, static_cast<std::int64_t>(field.maximum));
			auto edited = field.value;
			edited.kind = Vans::EditorAPI::GAFEditorValueKind::Int;
			edited.intValue = value;
			SetField(editorAPI, field.path, std::move(edited));
		}
		break;
	}
	case Vans::EditorAPI::GAFEditorPropertyKind::Float:
	{
		double value = field.value.kind == Vans::EditorAPI::GAFEditorValueKind::Int
			? static_cast<double>(field.value.intValue) : field.value.floatValue;
		if (ImGui::InputDouble("##value", &value, 0.0, 0.0, "%.6g",
			ImGuiInputTextFlags_EnterReturnsTrue))
		{
			if (field.hasMinimum) value = (std::max)(value, field.minimum);
			if (field.hasMaximum) value = (std::min)(value, field.maximum);
			auto edited = field.value;
			edited.kind = Vans::EditorAPI::GAFEditorValueKind::Float;
			edited.floatValue = value;
			SetField(editorAPI, field.path, std::move(edited));
		}
		break;
	}
	case Vans::EditorAPI::GAFEditorPropertyKind::Enum:
	{
		if (ImGui::BeginCombo("##value", field.value.stringValue.c_str()))
		{
			for (const std::string& option : field.enumValues)
				if (ImGui::Selectable(option.c_str(), option == field.value.stringValue))
				{
					auto edited = field.value;
					edited.kind = Vans::EditorAPI::GAFEditorValueKind::String;
					edited.stringValue = option;
					SetField(editorAPI, field.path, std::move(edited));
				}
			ImGui::EndCombo();
		}
		break;
	}
	case Vans::EditorAPI::GAFEditorPropertyKind::Vec2:
	case Vans::EditorAPI::GAFEditorPropertyKind::Vec3:
	case Vans::EditorAPI::GAFEditorPropertyKind::Vec4:
	case Vans::EditorAPI::GAFEditorPropertyKind::Quaternion:
	{
		const int count = field.kind == Vans::EditorAPI::GAFEditorPropertyKind::Vec2 ? 2 :
			field.kind == Vans::EditorAPI::GAFEditorPropertyKind::Vec3 ? 3 : 4;
		double values[4]{ 0.0, 0.0, 0.0,
			field.kind == Vans::EditorAPI::GAFEditorPropertyKind::Quaternion ? 1.0 : 0.0 };
		for (int index = 0; index < count && index < static_cast<int>(field.children.size()); ++index)
			values[index] = field.children[index].value.kind ==
				Vans::EditorAPI::GAFEditorValueKind::Int
				? static_cast<double>(field.children[index].value.intValue)
				: field.children[index].value.floatValue;
		if (ImGui::InputScalarN("##value", ImGuiDataType_Double, values, count,
			nullptr, nullptr, "%.6g", ImGuiInputTextFlags_EnterReturnsTrue))
		{
			char json[512]{};
			if (count == 2)
				std::snprintf(json, sizeof(json), "{\"x\":%.17g,\"y\":%.17g}",
					values[0], values[1]);
			else if (count == 3)
				std::snprintf(json, sizeof(json), "{\"x\":%.17g,\"y\":%.17g,\"z\":%.17g}",
					values[0], values[1], values[2]);
			else
				std::snprintf(json, sizeof(json),
					"{\"x\":%.17g,\"y\":%.17g,\"z\":%.17g,\"w\":%.17g}",
					values[0], values[1], values[2], values[3]);
			Vans::EditorAPI::GAFEditorValue edited;
			edited.kind = Vans::EditorAPI::GAFEditorValueKind::Object;
			edited.canonicalJson = json;
			SetField(editorAPI, field.path, std::move(edited));
		}
		break;
	}
	case Vans::EditorAPI::GAFEditorPropertyKind::Color:
	{
		float values[4]{ 0.0f, 0.0f, 0.0f, 1.0f };
		for (int index = 0; index < 4 && index < static_cast<int>(field.children.size()); ++index)
			values[index] = static_cast<float>(field.children[index].value.kind ==
				Vans::EditorAPI::GAFEditorValueKind::Int
				? static_cast<double>(field.children[index].value.intValue)
				: field.children[index].value.floatValue);
		if (ImGui::ColorEdit4("##value", values, ImGuiColorEditFlags_Float))
		{
			char json[512]{};
			std::snprintf(json, sizeof(json),
				"{\"r\":%.9g,\"g\":%.9g,\"b\":%.9g,\"a\":%.9g}",
				values[0], values[1], values[2], values[3]);
			Vans::EditorAPI::GAFEditorValue edited;
			edited.kind = Vans::EditorAPI::GAFEditorValueKind::Object;
			edited.canonicalJson = json;
			SetField(editorAPI, field.path, std::move(edited));
		}
		break;
	}
	case Vans::EditorAPI::GAFEditorPropertyKind::String:
	{
		char buffer[1024]{};
		std::snprintf(buffer, sizeof(buffer), "%s", field.value.stringValue.c_str());
		if (ImGui::InputText("##value", buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue))
		{
			auto edited = field.value;
			edited.kind = Vans::EditorAPI::GAFEditorValueKind::String;
			edited.stringValue = buffer;
			SetField(editorAPI, field.path, std::move(edited));
		}
		if (!field.enumValues.empty())
		{
			ImGui::SameLine();
			if (ImGui::SmallButton("...")) ImGui::OpenPopup("Registered types");
			HelpMarker("Choose a built-in record type");
			if (BeginPropertyPicker("Registered types"))
			{
				for (const auto& type : field.enumValues)
					if (ImGui::Selectable(type.c_str(), type == field.value.stringValue) &&
						type != field.value.stringValue)
					{
						auto edited = field.value;
						edited.kind = Vans::EditorAPI::GAFEditorValueKind::String;
						edited.stringValue = type;
						SetField(editorAPI, field.path, std::move(edited));
					}
				ImGui::EndPopup();
			}
		}
		break;
	}
	case Vans::EditorAPI::GAFEditorPropertyKind::Tag:
	{
		char buffer[1024]{};
		std::snprintf(buffer, sizeof(buffer), "%s", field.value.stringValue.c_str());
		if (ImGui::InputText("##value", buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue))
		{
			auto edited = field.value;
			edited.kind = Vans::EditorAPI::GAFEditorValueKind::String;
			edited.stringValue = buffer;
			SetField(editorAPI, field.path, std::move(edited));
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("..."))
		{
			m_TagPickerSearch.clear();
			ImGui::OpenPopup("Tag Picker");
		}
		HelpMarker("Choose a Gameplay Tag from the project dictionary");
		if (BeginPropertyPicker("Tag Picker"))
		{
			ImGui::InputTextWithHint("##search", "Search tags", &m_TagPickerSearch);
			for (const std::string& tag : m_TagCatalog)
				if (PickerMatches(tag, m_TagPickerSearch) &&
					ImGui::Selectable(tag.c_str(), tag == field.value.stringValue))
				{
					auto edited = field.value;
					edited.kind = Vans::EditorAPI::GAFEditorValueKind::String;
					edited.stringValue = tag;
					SetField(editorAPI, field.path, std::move(edited));
					ImGui::CloseCurrentPopup();
				}
			if (m_TagCatalog.empty()) ImGui::TextDisabled("No Gameplay Tags in the project");
			ImGui::EndPopup();
		}
		break;
	}
	case Vans::EditorAPI::GAFEditorPropertyKind::AssetReference:
	{
		char buffer[1024]{};
		std::snprintf(buffer, sizeof(buffer), "%s", field.value.stringValue.c_str());
		if (ImGui::InputText("##value", buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue))
		{
			auto edited = field.value;
			edited.kind = Vans::EditorAPI::GAFEditorValueKind::String;
			edited.stringValue = buffer;
			SetField(editorAPI, field.path, std::move(edited));
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("..."))
		{
			m_AssetPickerSearch.clear();
			ImGui::OpenPopup("Asset Picker");
		}
		HelpMarker("Choose a compatible project asset");
		if (BeginPropertyPicker("Asset Picker"))
		{
			ImGui::InputTextWithHint("##search", "Search assets", &m_AssetPickerSearch);
			bool any = false;
			for (const auto type : field.allowedAssetTypes)
				for (const auto& asset : assetAPI.QueryAssets({ type, false }))
				{
					if (!PickerMatches(asset.name, m_AssetPickerSearch) &&
						!PickerMatches(asset.relativePath, m_AssetPickerSearch))
						continue;
					any = true;
					const std::string label = asset.name + "##" + asset.guid;
					if (ImGui::Selectable(label.c_str()))
					{
						auto edited = field.value;
						edited.kind = Vans::EditorAPI::GAFEditorValueKind::String;
						edited.stringValue = asset.guid;
						SetField(editorAPI, field.path, std::move(edited));
						ImGui::CloseCurrentPopup();
					}
					if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", asset.relativePath.c_str());
				}
			if (!any) ImGui::TextDisabled(m_AssetPickerSearch.empty() ? "No compatible assets" : "No matching assets");
			ImGui::EndPopup();
		}
		break;
	}
	case Kind::Map:
		DrawMap(editorAPI, field);
		break;
	case Vans::EditorAPI::GAFEditorPropertyKind::Array:
	{
		ImGui::Text("%zu items", field.arraySize);
		ImGui::SameLine();
		std::size_t& selected = m_ArraySelection[field.path];
		const auto command = [&](Vans::EditorAPI::GAFEditorArrayOperation operation,
			std::size_t destination = 0)
		{
			Vans::EditorAPI::GAFEditorArrayEditRequest request;
			request.sourcePath = m_Path;
			request.fieldPath = field.path;
			request.operation = operation;
			request.index = selected;
			request.destinationIndex = destination;
			request.value = field.arrayElementDefault;
			const auto result = editorAPI.EditGAFAssetArray(request);
			ApplyOperation(result);
			return result.success;
		};
		if (ImGui::SmallButton("+") && command(Vans::EditorAPI::GAFEditorArrayOperation::Append))
			selected = field.arraySize;
		HelpMarker("Add item");
		ImGui::SameLine();
		if (ImGui::SmallButton("...")) ImGui::OpenPopup("Array actions");
		HelpMarker("Array actions");
		if (ImGui::BeginPopup("Array actions"))
		{
			if (field.arraySize)
			{
				selected = (std::min)(selected, field.arraySize - 1);
				std::uint64_t itemNumber = selected + 1;
				ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
				if (ImGui::InputScalar("Item", ImGuiDataType_U64, &itemNumber))
					selected = static_cast<std::size_t>(std::clamp<std::uint64_t>(itemNumber, 1, field.arraySize) - 1);
				if (ImGui::MenuItem("Duplicate") && command(Vans::EditorAPI::GAFEditorArrayOperation::Duplicate))
					++selected;
				if (ImGui::MenuItem("Move Up", nullptr, false, selected > 0) &&
					command(Vans::EditorAPI::GAFEditorArrayOperation::Move, selected - 1))
					--selected;
				if (ImGui::MenuItem("Move Down", nullptr, false, selected + 1 < field.arraySize) &&
					command(Vans::EditorAPI::GAFEditorArrayOperation::Move, selected + 1))
					++selected;
				if (ImGui::MenuItem("Remove") &&
					command(Vans::EditorAPI::GAFEditorArrayOperation::Remove))
					selected = field.arraySize > 1 ? (std::min)(selected, field.arraySize - 2) : 0;
			}
			if (ImGui::MenuItem("Edit JSON")) OpenStructuredEditor(field);
			if (!field.readOnly && !field.deprecated && field.canReset && ImGui::MenuItem("Reset to Default"))
				ApplyOperation(editorAPI.ResetGAFAssetField(m_Path, field.path));
			ImGui::EndPopup();
		}
		break;
	}
	default:
		if (field.registeredInputs && field.children.empty())
		{
			ImGui::TextDisabled("No parameters");
			ImGui::SameLine();
		}
		if (ImGui::SmallButton("Edit JSON")) OpenStructuredEditor(field);
		HelpMarker("Advanced structured JSON editor");
		break;
	}
	ImGui::EndDisabled();
	if (!field.readOnly && !field.deprecated && !field.isArrayElement && field.canReset &&
		field.kind != Vans::EditorAPI::GAFEditorPropertyKind::Array)
	{
		ImGui::SameLine();
		if (ImGui::SmallButton("R"))
			ApplyOperation(editorAPI.ResetGAFAssetField(m_Path, field.path));
		HelpMarker("Reset to default");
	}
	if (expanded)
		for (const auto& child : field.children)
			DrawProperty(editorAPI, assetAPI, child, depth + 1);
	ImGui::PopID();
}

void VansGameplayActionEditorWindow::DrawProperties(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI,
	Vans::EditorAPI::IAssetEditorAPI& assetAPI)
{
	// A property command can replace m_Document while the table is being drawn.
	const auto fields = m_Document.fields;
	std::vector<std::string> groups;
	std::unordered_set<std::string> seen;
	for (const auto& field : fields)
		if (field.visible && seen.insert(field.group).second) groups.push_back(field.group);
	for (const std::string& group : groups)
	{
		if (!VansEditorWidgets::SectionHeader(group.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) continue;
		ImGui::PushID(group.c_str());
		if (ImGui::BeginTable("##fields", 2,
			ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_None))
		{
			ImGui::TableSetupColumn("Field", ImGuiTableColumnFlags_WidthStretch, 0.40f);
			ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 0.60f);
			for (const auto& field : fields)
				if (field.group == group) DrawProperty(editorAPI, assetAPI, field);
			ImGui::EndTable();
		}
		ImGui::PopID();
	}
}

void VansGameplayActionEditorWindow::ApplyGraphOperation(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI,
	Vans::EditorAPI::GAFGraphEditRequest request)
{
	request.sourcePath = m_Path;
	const std::size_t previousNodeCount = m_Document.graph.nodes.size();
	const auto operation = request.operation;
	const auto result = editorAPI.EditGAFGraph(request);
	ApplyOperation(result);
	if (result.success && operation == Vans::EditorAPI::GAFGraphEditOperation::AddNode &&
		m_Document.graph.nodes.size() > previousNodeCount)
		m_SelectedGraphNode = m_Document.graph.nodes.back().guid;
	if (result.success && operation == Vans::EditorAPI::GAFGraphEditOperation::RemoveNode)
		m_SelectedGraphNode.clear();
}

void VansGameplayActionEditorWindow::DrawGraph(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI,
	Vans::EditorAPI::IAssetEditorAPI& assetAPI)
{
	if (!m_Document.graph.available)
	{
		ImGui::TextDisabled(u8"此资源没有 Action Graph 文档");
		return;
	}
	if (m_GraphCatalog.empty()) m_GraphCatalog = editorAPI.GetGAFGraphNodeCatalog();
	const auto& metrics = VansEditorTheme::Metrics();
	const float spacing = ImGui::GetStyle().ItemSpacing.y;
	const float availableHeight = ImGui::GetContentRegionAvail().y;
	const VansEditorWidgets::VansPanelIdentity originalIdentity;
	if (!ImGui::BeginTable("##gaf-graph-workbench", 3,
		ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp)) return;
	ImGui::TableSetupColumn("Palette", ImGuiTableColumnFlags_WidthStretch, metrics.graphLayout.leftRatio);
	ImGui::TableSetupColumn("Canvas", ImGuiTableColumnFlags_WidthStretch, 1.0f-metrics.graphLayout.leftRatio-metrics.graphLayout.rightRatio);
	ImGui::TableSetupColumn("Inspector", ImGuiTableColumnFlags_WidthStretch, metrics.graphLayout.rightRatio);
	ImGui::TableNextRow();
	ImGui::TableSetColumnIndex(0);
	VansEditorWidgets::PanelHeader(u8"图表", VansEditorIcon::Document);
	const float outlineHeight = availableHeight * metrics.graphLayout.outlineRatio;
	if (ImGui::BeginChild("##graph-outline", ImVec2(0, outlineHeight), true)) DrawGraphOutline();
	ImGui::EndChild();
	VansEditorWidgets::PanelHeader(u8"节点库", VansEditorIcon::Node);
	ImGui::SetNextItemWidth(-1);
	ImGui::InputTextWithHint("##graph-search", u8"搜索节点…", m_GraphSearch, sizeof(m_GraphSearch));
	if (ImGui::BeginChild("##graph-palette", ImVec2(0, 0), true)) DrawGraphPalette(editorAPI);
	ImGui::EndChild();

	ImGui::TableSetColumnIndex(1);
	VansEditorWidgets::PanelHeader(u8"节点图", VansEditorIcon::Node);
	ImGui::SetNextItemWidth(metrics.labelMinimum);
	ImGui::SliderFloat("Zoom", &m_GraphZoom, .75f, 1.5f, "%.2fx");
	ImGui::SameLine();
	if (VansEditorWidgets::HistoryButton("Reset View", u8"重置视图")) ResetGraphView();
	ImGui::SameLine();
	ImGui::TextDisabled(u8"%zu 节点 / %zu 连线", m_Document.graph.nodes.size(), m_Document.graph.edges.size());
	const float remaining = ImGui::GetContentRegionAvail().y;
	const float resultsHeight = std::max(metrics.rowHeight * 4, remaining * metrics.graphLayout.resultsRatio);
	DrawGraphCanvas(editorAPI, std::max(metrics.rowHeight * 3, remaining - resultsHeight - spacing));
	if (ImGui::BeginChild("##graph-results", ImVec2(0, 0), true)) DrawGraphResults();
	ImGui::EndChild();

	ImGui::TableSetColumnIndex(2);
	VansEditorWidgets::PanelHeader(u8"属性", VansEditorIcon::Settings);
	if (ImGui::BeginChild("##graph-inspector", ImVec2(0, 0), true))
	{
		// 原属性控件处于父窗口；改变滚动容器不改变字段和拾取器的身份。
		VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
		DrawGraphInspector(editorAPI, assetAPI);
	}
	ImGui::EndChild();
	ImGui::EndTable();
}

void VansGameplayActionEditorWindow::DrawGraphOutline()
{
	const auto slash = m_Path.find_last_of("/\\");
	const std::string name = m_Path.substr(slash == std::string::npos ? 0 : slash + 1);
	const bool open = ImGui::TreeNodeEx("##graph-document", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth,
		"%s", name.c_str());
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", m_Path.c_str());
	if (open)
	{
		for (const auto& node : m_Document.graph.nodes)
		{
			const auto type = std::find_if(m_GraphCatalog.begin(), m_GraphCatalog.end(),
				[&](const auto& item) { return item.type == node.type; });
			const char* caption = type == m_GraphCatalog.end() ? node.type.c_str() : type->displayName.c_str();
			if (VansEditorWidgets::IconSelectable(node.guid.c_str(), caption, VansEditorIcon::Node, node.guid == m_SelectedGraphNode))
				m_SelectedGraphNode = node.guid;
			HelpMarker(node.guid.c_str());
		}
		if (m_Document.graph.nodes.empty()) ImGui::TextDisabled(u8"暂无节点");
		ImGui::TreePop();
	}
}

void VansGameplayActionEditorWindow::AddGraphNode(Vans::EditorAPI::IGAFEditorAPI& editorAPI, const std::string& type)
{
	Vans::EditorAPI::GAFGraphEditRequest request;
	request.operation = Vans::EditorAPI::GAFGraphEditOperation::AddNode;
	request.nodeType = type;
	request.x = static_cast<double>((m_Document.graph.nodes.size() % 3) * 220);
	request.y = static_cast<double>((m_Document.graph.nodes.size() / 3) * 120);
	ApplyGraphOperation(editorAPI, std::move(request));
}

void VansGameplayActionEditorWindow::DrawGraphPalette(Vans::EditorAPI::IGAFEditorAPI& editorAPI)
{
	const VansEditorWidgets::VansPanelIdentity paletteIdentity;
	bool any = false;
	for (const auto& category : GraphNodeCategories(m_GraphCatalog))
	{
		const auto matches = [&](const auto& type)
		{
			return type.category == category && (m_GraphSearch[0] == '\0' ||
				type.displayName.find(m_GraphSearch) != std::string::npos ||
				type.type.find(m_GraphSearch) != std::string::npos);
		};
		if (std::none_of(m_GraphCatalog.begin(), m_GraphCatalog.end(), matches)) continue;
		any = true;
		if (m_GraphSearch[0]) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
		const bool open = ImGui::TreeNodeEx(category.data(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth,
			"     %s", category.data());
		const auto origin = ImGui::GetItemRectMin();
		DrawEditorIcon(VansEditorIcon::Folder, ImVec2(origin.x + ImGui::GetTreeNodeToLabelSpacing(), origin.y), ImGui::GetFontSize());
		if (open)
		{
			for (const auto& nodeType : m_GraphCatalog)
			{
				if (!matches(nodeType)) continue;
				VansEditorWidgets::VansPanelIdentityScope identity(paletteIdentity);
				ImGui::PushID(nodeType.type.c_str());
				ImGui::BeginDisabled(!nodeType.allowed);
				if (VansEditorWidgets::IconSelectable(nodeType.displayName.c_str(), nodeType.displayName.c_str(), VansEditorIcon::Node))
					AddGraphNode(editorAPI, nodeType.type);
				ImGui::EndDisabled();
				HelpMarker(nodeType.type.c_str());
				ImGui::PopID();
			}
			ImGui::TreePop();
		}
	}
	if (!any) ImGui::TextDisabled(u8"没有匹配的节点");
}

void VansGameplayActionEditorWindow::DrawGraphResults()
{
	if (!ImGui::BeginTabBar("##graph-results-tabs")) return;
	if (ImGui::BeginTabItem(u8"校验结果"))
	{
		DrawDiagnostics();
		ImGui::EndTabItem();
	}
	if (ImGui::BeginTabItem(u8"引用"))
	{
		if (m_Document.dependencies.empty()) ImGui::TextDisabled(u8"无依赖引用");
		for (const auto& dependency : m_Document.dependencies) ImGui::TextWrapped("%s", dependency.c_str());
		ImGui::EndTabItem();
	}
	ImGui::EndTabBar();
}

void VansGameplayActionEditorWindow::DrawGraphCanvas(Vans::EditorAPI::IGAFEditorAPI& editorAPI, float height)
{
	if (!ImGui::BeginChild("##graph-canvas", ImVec2(0.0f, height), true,
		ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
	{
		ImGui::EndChild();
		return;
	}
	const ImVec2 canvasOrigin = ImGui::GetCursorScreenPos();
	const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	drawList->AddRectFilled(canvasOrigin,ImVec2(canvasOrigin.x+canvasSize.x,canvasOrigin.y+canvasSize.y),
		VansEditorTheme::ColorU32(VansEditorColor::Surface3));
	const float canvasScale=m_GraphZoom*VansEditorTheme::ContentScale();
	const bool canvasHovered = ImGui::IsWindowHovered();
	if (canvasHovered && ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
	{
		const ImVec2 delta = ImGui::GetIO().MouseDelta;
		m_GraphPanX += delta.x;
		m_GraphPanY += delta.y;
	}
	for (int level = 0; level != 2; ++level)
	{
		const float grid = (level == 0 ? 8.0f : 32.0f) * canvasScale;
		const auto color = VansEditorTheme::ColorU32(VansEditorColor::Line, level == 0 ? .18f : .47f);
		for (float x = std::fmod(m_GraphPanX, grid); x < canvasSize.x; x += grid)
			drawList->AddLine(ImVec2(canvasOrigin.x + x, canvasOrigin.y), ImVec2(canvasOrigin.x + x, canvasOrigin.y + canvasSize.y), color);
		for (float y = std::fmod(m_GraphPanY, grid); y < canvasSize.y; y += grid)
			drawList->AddLine(ImVec2(canvasOrigin.x, canvasOrigin.y + y), ImVec2(canvasOrigin.x + canvasSize.x, canvasOrigin.y + y), color);
	}
	const ImVec2 nodeSize(180.0f * canvasScale, 78.0f * canvasScale);
	const auto logicalPosition = [&](const Vans::EditorAPI::GAFGraphNodeSnapshot& node)
	{
		const auto dragged = m_GraphDragPositions.find(node.guid);
		return dragged == m_GraphDragPositions.end()
			? std::array<float, 2>{ static_cast<float>(node.x), static_cast<float>(node.y) }
			: dragged->second;
	};
	// 缩略导航只投影已有节点和视口，点击只改变本窗口 pan，不提交作者编辑。
	const float scale = VansEditorTheme::ContentScale();
	const ImVec2 mapSize(std::min(160.0f * scale, canvasSize.x * .3f), std::min(100.0f * scale, canvasSize.y * .3f));
	const ImVec2 mapOrigin(canvasOrigin.x + canvasSize.x - mapSize.x - 8 * scale,
		canvasOrigin.y + canvasSize.y - mapSize.y - 8 * scale);
	ImVec2 boundsMin(-m_GraphPanX / canvasScale, -m_GraphPanY / canvasScale);
	ImVec2 boundsMax(boundsMin.x + canvasSize.x / canvasScale, boundsMin.y + canvasSize.y / canvasScale);
	for (const auto& node : m_Document.graph.nodes)
	{
		const auto position = logicalPosition(node);
		boundsMin.x = std::min(boundsMin.x, position[0]); boundsMin.y = std::min(boundsMin.y, position[1]);
		boundsMax.x = std::max(boundsMax.x, position[0] + 180); boundsMax.y = std::max(boundsMax.y, position[1] + 78);
	}
	const float mapScale = std::min((mapSize.x - 12 * scale) / std::max(1.0f, boundsMax.x - boundsMin.x),
		(mapSize.y - 12 * scale) / std::max(1.0f, boundsMax.y - boundsMin.y));
	const auto mapPoint = [&](float x, float y)
	{
		return ImVec2(mapOrigin.x + 6 * scale + (x - boundsMin.x) * mapScale,
			mapOrigin.y + 6 * scale + (y - boundsMin.y) * mapScale);
	};
	ImGui::SetCursorScreenPos(mapOrigin);
	ImGui::InvisibleButton("##graph-minimap", mapSize);
	if (mapScale > 0 && ImGui::IsItemClicked(ImGuiMouseButton_Left))
	{
		const auto mouse = ImGui::GetIO().MousePos;
		m_GraphPanX = canvasSize.x * .5f - (boundsMin.x + (mouse.x - mapOrigin.x - 6 * scale) / mapScale) * canvasScale;
		m_GraphPanY = canvasSize.y * .5f - (boundsMin.y + (mouse.y - mapOrigin.y - 6 * scale) / mapScale) * canvasScale;
	}
	else if (mapScale > 0 && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
	{
		// 只消费鼠标位移；重新适配中的缩略图边界不能让静止按压持续改变视口。
		const auto delta = ImGui::GetIO().MouseDelta;
		m_GraphPanX -= delta.x / mapScale * canvasScale;
		m_GraphPanY -= delta.y / mapScale * canvasScale;
	}
	const auto screenPosition = [&](const Vans::EditorAPI::GAFGraphNodeSnapshot& node)
	{
		const auto position = logicalPosition(node);
		return ImVec2(canvasOrigin.x + m_GraphPanX + position[0] * canvasScale,
			canvasOrigin.y + m_GraphPanY + position[1] * canvasScale);
	};
	for (const auto& edge : m_Document.graph.edges)
	{
		const auto from = std::find_if(m_Document.graph.nodes.begin(), m_Document.graph.nodes.end(),
			[&](const auto& node) { return node.guid == edge.from; });
		const auto to = std::find_if(m_Document.graph.nodes.begin(), m_Document.graph.nodes.end(),
			[&](const auto& node) { return node.guid == edge.to; });
		if (from == m_Document.graph.nodes.end() || to == m_Document.graph.nodes.end()) continue;
		const ImVec2 fromPosition = screenPosition(*from);
		const ImVec2 toPosition = screenPosition(*to);
		const ImVec2 start(fromPosition.x + nodeSize.x, fromPosition.y + nodeSize.y * 0.62f);
		const ImVec2 end(toPosition.x, toPosition.y + nodeSize.y * 0.62f);
		const float tangent = (std::max)(60.0f, std::abs(end.x - start.x) * 0.45f);
		drawList->AddBezierCubic(start, ImVec2(start.x + tangent, start.y),
			ImVec2(end.x - tangent, end.y), end, VansEditorTheme::ColorU32(VansEditorColor::Info,0.86f), 2.0f*canvasScale);
	}
	std::optional<Vans::EditorAPI::GAFGraphEditRequest> deferredGraphEdit;
	for (const auto& node : m_Document.graph.nodes)
	{
		const ImVec2 position = screenPosition(node);
		const bool selected = node.guid == m_SelectedGraphNode;
		const bool entry = node.guid == m_Document.graph.entryNode;
		const ImU32 typeColor=VansEditorTheme::ColorU32(node.nodeKind=="Latent" ? VansEditorColor::Success :
			node.nodeKind=="Transaction" ? VansEditorColor::Warning :
			(node.nodeKind=="Command" || node.nodeKind=="SubAction") ? VansEditorColor::Info : VansEditorColor::Secondary);
		drawList->AddRectFilled(position, ImVec2(position.x + nodeSize.x, position.y + nodeSize.y),
			VansEditorTheme::ColorU32(VansEditorColor::Surface1), ImGui::GetStyle().FrameRounding);
		drawList->AddRectFilledMultiColor(position,ImVec2(position.x+nodeSize.x,position.y+27.0f*canvasScale),
			VansEditorTheme::ColorU32(VansEditorColor::Surface2),VansEditorTheme::ColorU32(VansEditorColor::Surface2),
			VansEditorTheme::ColorU32(VansEditorColor::Surface1),VansEditorTheme::ColorU32(VansEditorColor::Surface1));
		drawList->AddRectFilled(ImVec2(position.x+2*canvasScale,position.y+2*canvasScale),
			ImVec2(position.x+5*canvasScale,position.y+25*canvasScale),typeColor);
		drawList->AddRect(position, ImVec2(position.x + nodeSize.x, position.y + nodeSize.y),
			VansEditorTheme::ColorU32(selected ? VansEditorColor::Warning : entry ? VansEditorColor::Success :
			VansEditorColor::ControlBorder),ImGui::GetStyle().FrameRounding,0,(selected?2.0f:1.0f)*canvasScale);
		drawList->AddLine(ImVec2(position.x, position.y + 27.0f*canvasScale),
			ImVec2(position.x + nodeSize.x, position.y + 27.0f*canvasScale), VansEditorTheme::ColorU32(VansEditorColor::Line));
		const auto type = std::find_if(m_GraphCatalog.begin(), m_GraphCatalog.end(),
			[&](const auto& item) { return item.type == node.type; });
		const std::string title = type == m_GraphCatalog.end() ? node.type : type->displayName;
		DrawEditorIcon(VansEditorIcon::Node, ImVec2(position.x + 7 * canvasScale, position.y + 5 * canvasScale), 17 * canvasScale);
		drawList->PushClipRect(ImVec2(position.x+6*canvasScale,position.y),
			ImVec2(position.x+nodeSize.x-6*canvasScale,position.y+nodeSize.y),true);
		drawList->AddText(ImGui::GetFont(),ImGui::GetFontSize()*m_GraphZoom,
			ImVec2(position.x + 29.0f*canvasScale, position.y + 6.0f*canvasScale), VansEditorTheme::ColorU32(VansEditorColor::Text),
			title.c_str());
		drawList->AddText(ImGui::GetFont(),ImGui::GetFontSize()*m_GraphZoom,
			ImVec2(position.x + 9.0f*canvasScale, position.y + 36.0f*canvasScale),
			VansEditorTheme::ColorU32(VansEditorColor::Muted), node.guid.c_str());
		drawList->PopClipRect();
		drawList->AddCircleFilled(ImVec2(position.x, position.y + nodeSize.y * 0.62f),
			4.0f*canvasScale, VansEditorTheme::ColorU32(VansEditorColor::Secondary));
		drawList->AddCircleFilled(ImVec2(position.x + nodeSize.x, position.y + nodeSize.y * 0.62f),
			4.0f*canvasScale, VansEditorTheme::ColorU32(VansEditorColor::Info));
		ImGui::SetCursorScreenPos(position);
		ImGui::PushID(node.guid.c_str());
		ImGui::InvisibleButton("##node", nodeSize, ImGuiButtonFlags_MouseButtonLeft |
			ImGuiButtonFlags_MouseButtonRight);
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s\n%s",title.c_str(),node.nodeKind.c_str(),node.guid.c_str());
		if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) m_SelectedGraphNode = node.guid;
		if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
		{
			auto draggedPosition = m_GraphDragPositions.find(node.guid);
			if (draggedPosition == m_GraphDragPositions.end())
				draggedPosition = m_GraphDragPositions.emplace(node.guid, logicalPosition(node)).first;
			auto& dragged = draggedPosition->second;
			const ImVec2 delta = ImGui::GetIO().MouseDelta;
			dragged[0] += delta.x / canvasScale;
			dragged[1] += delta.y / canvasScale;
		}
		if (ImGui::IsItemDeactivated() && m_GraphDragPositions.find(node.guid) != m_GraphDragPositions.end())
		{
			const auto moved = m_GraphDragPositions[node.guid];
			m_GraphDragPositions.erase(node.guid);
			Vans::EditorAPI::GAFGraphEditRequest request;
			request.operation = Vans::EditorAPI::GAFGraphEditOperation::MoveNode;
			request.nodeGuid = node.guid;
			request.x = moved[0];
			request.y = moved[1];
			deferredGraphEdit = std::move(request);
		}
		if (ImGui::BeginPopupContextItem("##node-menu"))
		{
			if (ImGui::MenuItem("Set as Entry", nullptr, entry))
			{
				Vans::EditorAPI::GAFGraphEditRequest request;
				request.operation = Vans::EditorAPI::GAFGraphEditOperation::SetEntryNode;
				request.nodeGuid = node.guid;
				deferredGraphEdit = std::move(request);
			}
			if (ImGui::MenuItem("Delete"))
			{
				Vans::EditorAPI::GAFGraphEditRequest request;
				request.operation = Vans::EditorAPI::GAFGraphEditOperation::RemoveNode;
				request.nodeGuid = node.guid;
				deferredGraphEdit = std::move(request);
			}
			ImGui::EndPopup();
		}
		ImGui::PopID();
	}
	drawList->PushClipRect(mapOrigin, ImVec2(mapOrigin.x + mapSize.x, mapOrigin.y + mapSize.y), true);
	drawList->AddRectFilled(mapOrigin, ImVec2(mapOrigin.x + mapSize.x, mapOrigin.y + mapSize.y), VansEditorTheme::ColorU32(VansEditorColor::Surface1, .95f));
	drawList->AddRect(mapOrigin, ImVec2(mapOrigin.x + mapSize.x, mapOrigin.y + mapSize.y), VansEditorTheme::ColorU32(VansEditorColor::ControlBorder));
	for (const auto& edge : m_Document.graph.edges)
	{
		const auto from = std::find_if(m_Document.graph.nodes.begin(), m_Document.graph.nodes.end(), [&](const auto& node) { return node.guid == edge.from; });
		const auto to = std::find_if(m_Document.graph.nodes.begin(), m_Document.graph.nodes.end(), [&](const auto& node) { return node.guid == edge.to; });
		if (from == m_Document.graph.nodes.end() || to == m_Document.graph.nodes.end()) continue;
		const auto a = logicalPosition(*from); const auto b = logicalPosition(*to);
		drawList->AddLine(mapPoint(a[0] + 180, a[1] + 39), mapPoint(b[0], b[1] + 39), VansEditorTheme::ColorU32(VansEditorColor::Secondary));
	}
	for (const auto& node : m_Document.graph.nodes)
	{
		const auto position = logicalPosition(node);
		drawList->AddRectFilled(mapPoint(position[0], position[1]), mapPoint(position[0] + 180, position[1] + 78),
			VansEditorTheme::ColorU32(node.guid == m_SelectedGraphNode ? VansEditorColor::Warning : VansEditorColor::Secondary));
	}
	drawList->AddRect(mapPoint(-m_GraphPanX / canvasScale, -m_GraphPanY / canvasScale),
		mapPoint((canvasSize.x - m_GraphPanX) / canvasScale, (canvasSize.y - m_GraphPanY) / canvasScale),
		VansEditorTheme::ColorU32(VansEditorColor::Warning));
	drawList->PopClipRect();
	ImGui::SetCursorScreenPos(canvasOrigin);
	ImGui::Dummy(canvasSize);
	ImGui::EndChild();
	if (deferredGraphEdit) ApplyGraphOperation(editorAPI, std::move(*deferredGraphEdit));

}

void VansGameplayActionEditorWindow::DrawGraphInspector(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI, Vans::EditorAPI::IAssetEditorAPI& assetAPI)
{
	const auto selected = std::find_if(m_Document.graph.nodes.begin(), m_Document.graph.nodes.end(),
		[&](const auto& node) { return node.guid == m_SelectedGraphNode; });
	if (selected == m_Document.graph.nodes.end())
	{
		ImGui::TextDisabled(u8"选择节点查看属性");
		return;
	}
	const auto nodeType = std::find_if(m_GraphCatalog.begin(), m_GraphCatalog.end(),
		[&](const auto& item) { return item.type == selected->type; });
	ImGui::TextUnformatted(nodeType == m_GraphCatalog.end()
		? selected->type.c_str() : nodeType->displayName.c_str());
	ImGui::TextDisabled("%s", selected->guid.c_str());
	if (selected->guid != m_Document.graph.entryNode && ImGui::Button("Set Entry"))
	{
		Vans::EditorAPI::GAFGraphEditRequest request;
		request.operation = Vans::EditorAPI::GAFGraphEditOperation::SetEntryNode;
		request.nodeGuid = selected->guid;
		ApplyGraphOperation(editorAPI, std::move(request));
		return;
	}
	VansEditorWidgets::GroupHeader(u8"连接");
	char outputBuffer[128]{};
	std::snprintf(outputBuffer, sizeof(outputBuffer), "%s", m_GraphConnectOutput.c_str());
	ImGui::SetNextItemWidth(-1.0f);
	if (ImGui::InputTextWithHint("##output-pin", u8"输出端口", outputBuffer,
		sizeof(outputBuffer))) m_GraphConnectOutput = outputBuffer;
	if (nodeType != m_GraphCatalog.end())
	{
		for (const auto& pin : nodeType->pins)
			if (!pin.input && pin.name != "*" && pin.name.find('*') == std::string::npos)
			{
				VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(pin.name.c_str()).x + ImGui::GetStyle().FramePadding.x * 2);
				if (ImGui::SmallButton(pin.name.c_str())) m_GraphConnectOutput = pin.name;
			}
	}
	const float targetRight = VansEditorWidgets::BeginPropertyValue(u8"目标节点");
	if (ImGui::BeginCombo("Target", m_GraphConnectTarget.empty()
		? u8"选择节点" : m_GraphConnectTarget.c_str()))
	{
		for (const auto& target : m_Document.graph.nodes)
			if (target.guid != selected->guid && ImGui::Selectable(target.guid.c_str(),
				target.guid == m_GraphConnectTarget)) m_GraphConnectTarget = target.guid;
		ImGui::EndCombo();
	}
	VansEditorWidgets::EndPropertyValue(targetRight);
	ImGui::BeginDisabled(m_GraphConnectOutput.empty() || m_GraphConnectTarget.empty());
	if (ImGui::Button("Connect", ImVec2(-1.0f, 0.0f)))
	{
		Vans::EditorAPI::GAFGraphEditRequest request;
		request.operation = Vans::EditorAPI::GAFGraphEditOperation::Connect;
		request.fromNode = selected->guid;
		request.outputPin = m_GraphConnectOutput;
		request.toNode = m_GraphConnectTarget;
		ApplyGraphOperation(editorAPI, std::move(request));
		ImGui::EndDisabled();
		return;
	}
	ImGui::EndDisabled();
	VansEditorWidgets::GroupHeader(u8"节点属性");
	if (nodeType != m_GraphCatalog.end())
	{
		for (const auto& property : nodeType->properties)
		{
			const auto current = std::find_if(selected->propertyValues.begin(),
				selected->propertyValues.end(), [&](const auto& value)
				{ return value.name == property.name; });
			Vans::EditorAPI::GAFEditorValue value = current == selected->propertyValues.end()
				? property.defaultValue : current->value;
			ImGui::PushID(property.name.c_str());
			VansEditorWidgets::BeginProperty(property.displayName);
			bool edited = false;
			if (property.kind == Vans::EditorAPI::GAFEditorPropertyKind::Bool)
			{
				edited = ImGui::Checkbox("##value", &value.boolValue);
				value.kind = Vans::EditorAPI::GAFEditorValueKind::Bool;
			}
			else if (property.kind == Vans::EditorAPI::GAFEditorPropertyKind::Int)
			{
				edited = ImGui::InputScalar("##value", ImGuiDataType_S64, &value.intValue,
					nullptr, nullptr, nullptr, ImGuiInputTextFlags_EnterReturnsTrue);
				value.kind = Vans::EditorAPI::GAFEditorValueKind::Int;
			}
			else if (property.kind == Vans::EditorAPI::GAFEditorPropertyKind::Float)
			{
				edited = ImGui::InputDouble("##value", &value.floatValue, 0.0, 0.0, "%.6g",
					ImGuiInputTextFlags_EnterReturnsTrue);
				value.kind = Vans::EditorAPI::GAFEditorValueKind::Float;
			}
			else if (property.kind == Vans::EditorAPI::GAFEditorPropertyKind::String)
			{
				char buffer[512]{};
				std::snprintf(buffer, sizeof(buffer), "%s", value.stringValue.c_str());
				edited = ImGui::InputText("##value", buffer, sizeof(buffer),
					ImGuiInputTextFlags_EnterReturnsTrue);
				if (edited) value.stringValue = buffer;
				value.kind = Vans::EditorAPI::GAFEditorValueKind::String;
			}
			else if (property.kind == Vans::EditorAPI::GAFEditorPropertyKind::AssetReference)
			{
				char buffer[512]{};
				std::snprintf(buffer, sizeof(buffer), "%s", value.stringValue.c_str());
				const float browseWidth = ImGui::CalcTextSize("...").x + ImGui::GetStyle().FramePadding.x * 2;
				ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - browseWidth - ImGui::GetStyle().ItemSpacing.x));
				edited = ImGui::InputText("##value", buffer, sizeof(buffer),
					ImGuiInputTextFlags_EnterReturnsTrue);
				if (edited) value.stringValue = buffer;
				value.kind = Vans::EditorAPI::GAFEditorValueKind::String;
				ImGui::SameLine();
				if (ImGui::SmallButton("..."))
				{
					m_AssetPickerSearch.clear();
					ImGui::OpenPopup("Graph Asset Picker");
				}
				if (BeginPropertyPicker("Graph Asset Picker"))
				{
					ImGui::InputTextWithHint("##search", "Search assets", &m_AssetPickerSearch);
					bool any = false;
					for (const auto type : property.allowedAssetTypes)
						for (const auto& asset : assetAPI.QueryAssets({ type, false }))
						{
							if (!PickerMatches(asset.name, m_AssetPickerSearch) &&
								!PickerMatches(asset.relativePath, m_AssetPickerSearch)) continue;
							any = true;
							const std::string label = asset.name + "##" + asset.guid;
							if (ImGui::Selectable(label.c_str()))
							{
								value.stringValue = asset.guid;
								edited = true;
								ImGui::CloseCurrentPopup();
							}
							if (ImGui::IsItemHovered())
								ImGui::SetTooltip("%s", asset.relativePath.c_str());
						}
					if (!any) ImGui::TextDisabled("No compatible assets");
					ImGui::EndPopup();
				}
			}
			else if (property.kind == Vans::EditorAPI::GAFEditorPropertyKind::Array)
			{
				auto items = nlohmann::ordered_json::parse(value.canonicalJson, nullptr, false);
				if (items.is_array())
				{
					for (std::size_t index = 0; index < items.size(); ++index)
					{
						ImGui::PushID(static_cast<int>(index));
						const bool remove = ImGui::SmallButton("-");
						HelpMarker("Remove item");
						if (remove)
						{
							items.erase(items.begin() + static_cast<std::ptrdiff_t>(index));
							edited = true;
							ImGui::PopID();
							break;
						}
						ImGui::SameLine();
						ImGui::SetNextItemWidth(-1.0f);
						auto item = items[index].is_string() ? items[index].get<std::string>() : std::string();
						if (ImGui::InputText("##item", &item, ImGuiInputTextFlags_EnterReturnsTrue))
						{
							items[index] = std::move(item);
							edited = true;
						}
						ImGui::PopID();
					}
					if (ImGui::SmallButton("+"))
					{
						items.push_back("");
						edited = true;
					}
					HelpMarker("Add item");
					if (edited)
					{
						value.kind = Vans::EditorAPI::GAFEditorValueKind::Array;
						value.canonicalJson = items.dump();
					}
				}
				else if (ImGui::SmallButton("Replace with empty list"))
				{
					value.kind = Vans::EditorAPI::GAFEditorValueKind::Array;
					value.canonicalJson = "[]";
					edited = true;
				}
			}
			else if (ImGui::Button("Edit JSON", ImVec2(-1.0f, 0.0f)))
			{
				m_GraphPropertyNode = selected->guid;
				m_GraphPropertyName = property.name;
				m_GraphPropertyKind = Vans::EditorAPI::GAFEditorValueKind::Json;
				const std::size_t capacity = (std::max<std::size_t>)(
					65536, value.canonicalJson.size() + 1024);
				m_GraphPropertyBuffer.assign(capacity, '\0');
				std::memcpy(m_GraphPropertyBuffer.data(), value.canonicalJson.data(),
					(std::min)(value.canonicalJson.size(), capacity - 1));
				m_GraphPropertyEditorOpen = true;
			}
			if (edited)
			{
				Vans::EditorAPI::GAFGraphEditRequest request;
				request.operation = Vans::EditorAPI::GAFGraphEditOperation::SetNodeProperty;
				request.nodeGuid = selected->guid;
				request.propertyName = property.name;
				request.value = std::move(value);
				ApplyGraphOperation(editorAPI, std::move(request));
				ImGui::PopID();
					return;
			}
			ImGui::PopID();
		}
	}
	VansEditorWidgets::GroupHeader(u8"已有连线");
	for (const auto& edge : m_Document.graph.edges)
	{
		if (edge.from != selected->guid && edge.to != selected->guid) continue;
		ImGui::PushID(static_cast<int>(edge.index));
		ImGui::TextWrapped("%s.%s -> %s", edge.from.c_str(), edge.output.c_str(), edge.to.c_str());
		ImGui::SameLine();
		if (ImGui::SmallButton("x"))
		{
			Vans::EditorAPI::GAFGraphEditRequest request;
			request.operation = Vans::EditorAPI::GAFGraphEditOperation::Disconnect;
			request.fromNode = edge.from;
			request.outputPin = edge.output;
			request.toNode = edge.to;
			ApplyGraphOperation(editorAPI, std::move(request));
			ImGui::PopID();
			return;
		}
		ImGui::PopID();
	}
}

void VansGameplayActionEditorWindow::DrawGraphPropertyEditor(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI)
{
	if (m_GraphPropertyEditorOpen)
	{
		ImGui::OpenPopup("Edit Graph Node Property");
		m_GraphPropertyEditorOpen = false;
	}
	VansEditorWidgets::PrepareDialogWindow();
	if (!ImGui::BeginPopupModal("Edit Graph Node Property", nullptr,
		ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking)) return;
	VansEditorWidgets::PanelHeader(u8"编辑图节点属性", VansEditorIcon::Document);
	const VansEditorWidgets::VansPanelIdentity identity;
	ImGui::BeginChild("##editor-body", ImVec2(0, -ImGui::GetFrameHeightWithSpacing()));
	{
		VansEditorWidgets::VansPanelIdentityScope scope(identity);
		ImGui::TextWrapped("%s / %s", m_GraphPropertyNode.c_str(), m_GraphPropertyName.c_str());
		ImGui::InputTextMultiline("##graph-property-json", m_GraphPropertyBuffer.data(),
			m_GraphPropertyBuffer.size(), ImVec2(-FLT_MIN, (std::max)(ImGui::GetTextLineHeight() * 3, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 2)), ImGuiInputTextFlags_AllowTabInput);
		if (!m_LastError.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Error));
			ImGui::TextWrapped("%s", m_LastError.c_str());
			ImGui::PopStyleColor();
		}
	}
	ImGui::EndChild();
	if (VansEditorWidgets::HistoryButton("Apply", u8"应用"))
	{
		Vans::EditorAPI::GAFGraphEditRequest request;
		request.operation = Vans::EditorAPI::GAFGraphEditOperation::SetNodeProperty;
		request.nodeGuid = m_GraphPropertyNode;
		request.propertyName = m_GraphPropertyName;
		request.value.kind = m_GraphPropertyKind;
		request.value.canonicalJson = m_GraphPropertyBuffer.data();
		request.sourcePath = m_Path;
		const auto result = editorAPI.EditGAFGraph(request);
		ApplyOperation(result);
		if (result.success)
			ImGui::CloseCurrentPopup();
	}
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"取消").x + ImGui::GetStyle().FramePadding.x * 2);
	if (VansEditorWidgets::HistoryButton("Cancel", u8"取消")) ImGui::CloseCurrentPopup();
	ImGui::EndPopup();
}

void VansGameplayActionEditorWindow::DrawDiff(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI)
{
	const bool refresh = ImGui::Button("Refresh Diff");
	if (refresh || (!m_Diff.success && m_Diff.message.empty()))
		m_Diff = editorAPI.DiffGAFAsset(m_Path, m_BaselineCanonicalJson);
	if (!m_Diff.success)
	{
		ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error), "%s", m_Diff.message.c_str());
		return;
	}
	if (m_Diff.entries.empty())
	{
		ImGui::TextDisabled("No semantic changes");
		return;
	}
	if (ImGui::BeginTable("##gaf-diff", 2,
		(ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize) | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable))
	{
		ImGui::TableSetupColumn("Change", ImGuiTableColumnFlags_WidthFixed, 90.0f);
		ImGui::TableSetupColumn("Field");
		ImGui::TableHeadersRow();
		for (const auto& entry : m_Diff.entries)
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(ChangeLabel(entry.kind));
			ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(entry.fieldPath.c_str());
		}
		ImGui::EndTable();
	}
}


void VansGameplayActionEditorWindow::DrawStructuredEditor(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI)
{
	if (m_StructuredEditorOpen)
	{
		ImGui::OpenPopup("Edit Structured Value");
		m_StructuredEditorOpen = false;
	}
	VansEditorWidgets::PrepareDialogWindow();
	if (!ImGui::BeginPopupModal("Edit Structured Value", nullptr,
		ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking)) return;
	VansEditorWidgets::PanelHeader(u8"编辑结构化值", VansEditorIcon::Document);
	const VansEditorWidgets::VansPanelIdentity identity;
	ImGui::BeginChild("##editor-body", ImVec2(0, -ImGui::GetFrameHeightWithSpacing()));
	{
		VansEditorWidgets::VansPanelIdentityScope scope(identity);
		ImGui::TextWrapped("%s", m_StructuredPath.c_str());
		ImGui::InputTextMultiline("##json", m_StructuredBuffer.data(), m_StructuredBuffer.size(),
			ImVec2(-FLT_MIN, (std::max)(ImGui::GetTextLineHeight() * 3, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 2)), ImGuiInputTextFlags_AllowTabInput);
		if (!m_LastError.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Error));
			ImGui::TextWrapped("%s", m_LastError.c_str());
			ImGui::PopStyleColor();
		}
	}
	ImGui::EndChild();
	if (VansEditorWidgets::HistoryButton("Apply", u8"应用"))
	{
		Vans::EditorAPI::GAFEditorValue value;
		value.kind = m_StructuredKind;
		value.canonicalJson = m_StructuredBuffer.data();
		Vans::EditorAPI::GAFEditorFieldEditRequest request;
		request.sourcePath = m_Path;
		request.fieldPath = m_StructuredPath;
		request.value = std::move(value);
		const auto result = editorAPI.SetGAFAssetField(request);
		ApplyOperation(result);
		if (result.success)
			ImGui::CloseCurrentPopup();
	}
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"取消").x + ImGui::GetStyle().FramePadding.x * 2);
	if (VansEditorWidgets::HistoryButton("Cancel", u8"取消")) ImGui::CloseCurrentPopup();
	ImGui::EndPopup();
}

void VansGameplayActionEditorWindow::DrawCloseConfirmation(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI)
{
	if (m_CloseRequested)
	{
		if (!m_Document.dirty)
		{
			CompleteClose();
			return;
		}
		ImGui::OpenPopup("Unsaved GAF Asset");
		m_CloseRequested = false;
	}
	VansEditorWidgets::PrepareCompactPopup(true);
	if (!ImGui::BeginPopupModal("Unsaved GAF Asset", nullptr,
		ImGuiWindowFlags_AlwaysAutoResize)) return;
	VansEditorWidgets::PanelHeader(u8"未保存的 GAF 资源", VansEditorIcon::Document);
	ImGui::TextWrapped("%s", m_Document.sourcePath.c_str());
	if (!m_PendingOpenPath.empty())
		ImGui::TextWrapped(u8"打开 %s", m_PendingOpenPath.c_str());
	if (!m_LastError.empty())
	{
		ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Error));
		ImGui::TextWrapped("%s", m_LastError.c_str());
		ImGui::PopStyleColor();
	}
	if (VansEditorWidgets::HistoryButton("Save", u8"保存并关闭") && Save(editorAPI))
	{
		ImGui::CloseCurrentPopup();
		CompleteClose();
	}
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"放弃并关闭").x + ImGui::GetStyle().FramePadding.x * 2);
	if (VansEditorWidgets::HistoryButton("Discard", u8"放弃并关闭"))
	{
		const auto result = editorAPI.RevertGAFAsset(m_Path);
		ApplyOperation(result);
		if (result.success)
		{
			ImGui::CloseCurrentPopup();
			CompleteClose();
		}
	}
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"取消").x + ImGui::GetStyle().FramePadding.x * 2);
	if (VansEditorWidgets::HistoryButton("Cancel", u8"取消"))
	{
		m_PendingOpenPath.clear();
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();
}

void VansGameplayActionEditorWindow::ShowWindow(
	Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IGAFEditorAPI& gafAPI = editorAPI;
	Vans::EditorAPI::IAssetEditorAPI& assetAPI = editorAPI;
	if (!m_IsOpen) return;
	if (m_NeedsRefresh) Refresh(gafAPI);
	bool open = true;
	const auto slash = m_Path.find_last_of("/\\");
	const std::string title = m_Path.substr(slash == std::string::npos ? 0 : slash + 1) +
		(m_Document.dirty ? " *" : "") + " — " + (m_Document.assetKind.empty() ? "GAF" : m_Document.assetKind) +
		u8" 编辑器###GameplayActionEditor";
	VansEditorWidgets::PrepareDocumentWindow();
	if (m_FocusRequested)
	{
		ImGui::SetNextWindowFocus();
		m_FocusRequested = false;
	}
	const bool visible = ImGui::Begin(title.c_str(), &open, ImGuiWindowFlags_MenuBar);
	if (visible)
	{
		DrawMenuBar(gafAPI);
		if (!m_Document.success)
		{
			ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error), "%s", m_LastError.c_str());
		}
		else
		{
			DrawToolbar(gafAPI);
			if (!m_LastError.empty())
				ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error), "%s", m_LastError.c_str());
			VansGraphics::VansEditorWidgets::TaskSpacing();
			if (ImGui::BeginTabBar("##gaf-tabs"))
			{
				if (ImGui::BeginTabItem("Overview")) { DrawOverview(); ImGui::EndTabItem(); }
				if (m_Document.graph.available && ImGui::BeginTabItem("Graph", nullptr,
					m_SelectGraphOnOpen ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None))
				{
					m_SelectGraphOnOpen = false;
					DrawGraph(gafAPI, assetAPI);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Properties")) { DrawProperties(gafAPI, assetAPI); ImGui::EndTabItem(); }
				if (ImGui::BeginTabItem("Semantic Diff")) { DrawDiff(gafAPI); ImGui::EndTabItem(); }
				ImGui::EndTabBar();
			}
		}
	}
	if (!open) m_CloseRequested = true;
	DrawStructuredEditor(gafAPI);
	DrawGraphPropertyEditor(gafAPI);
	DrawCloseConfirmation(gafAPI);
	ImGui::End();
}
}
