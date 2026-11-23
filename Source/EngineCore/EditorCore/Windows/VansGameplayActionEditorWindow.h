#pragma once

#include "VansBaseWindowComponent.h"
#include "../../EngineAPILayer/Public/GAFEditorDTOs.h"

#include <array>
#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace Vans::EditorAPI { class IAssetEditorAPI; class IGAFEditorAPI; }

namespace VansGraphics
{
class VansGameplayActionEditorWindow final : public VansBaseWindowComponent
{
public:
	void Open(const std::string& sourcePath);
	void Close();
	bool IsOpen() const { return m_IsOpen; }
	void ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI) override;

private:
	void Refresh(Vans::EditorAPI::IGAFEditorAPI& editorAPI);
	void ApplyOperation(const Vans::EditorAPI::GAFEditorOperationResult& result);
	bool Save(Vans::EditorAPI::IGAFEditorAPI& editorAPI);
	void CompleteClose();
	void ResetGraphView();
	void DrawMenuBar(Vans::EditorAPI::IGAFEditorAPI& editorAPI);
	void DrawToolbar(Vans::EditorAPI::IGAFEditorAPI& editorAPI);
	void DrawOverview();
	void DrawProperties(
		Vans::EditorAPI::IGAFEditorAPI& editorAPI,
		Vans::EditorAPI::IAssetEditorAPI& assetAPI);
	void DrawMap(Vans::EditorAPI::IGAFEditorAPI& editorAPI,
		const Vans::EditorAPI::GAFEditorFieldSnapshot& field);
	void DrawProperty(
		Vans::EditorAPI::IGAFEditorAPI& editorAPI,
		Vans::EditorAPI::IAssetEditorAPI& assetAPI,
		const Vans::EditorAPI::GAFEditorFieldSnapshot& field,
		unsigned depth = 0);
	void DrawDiagnostics() const;
	void DrawDiff(Vans::EditorAPI::IGAFEditorAPI& editorAPI);
	void DrawGraph(
		Vans::EditorAPI::IGAFEditorAPI& editorAPI,
		Vans::EditorAPI::IAssetEditorAPI& assetAPI);
	void DrawGraphOutline();
	void AddGraphNode(Vans::EditorAPI::IGAFEditorAPI& editorAPI, const std::string& type);
	void DrawGraphPalette(Vans::EditorAPI::IGAFEditorAPI& editorAPI);
	void DrawGraphCanvas(Vans::EditorAPI::IGAFEditorAPI& editorAPI, float height);
	void DrawGraphInspector(Vans::EditorAPI::IGAFEditorAPI& editorAPI,
		Vans::EditorAPI::IAssetEditorAPI& assetAPI);
	void DrawGraphResults();
	void DrawGraphPropertyEditor(Vans::EditorAPI::IGAFEditorAPI& editorAPI);
	void ApplyGraphOperation(
		Vans::EditorAPI::IGAFEditorAPI& editorAPI,
		Vans::EditorAPI::GAFGraphEditRequest request);
	void OpenStructuredEditor(const Vans::EditorAPI::GAFEditorFieldSnapshot& field);
	void DrawStructuredEditor(Vans::EditorAPI::IGAFEditorAPI& editorAPI);
	void DrawCloseConfirmation(Vans::EditorAPI::IGAFEditorAPI& editorAPI);
	void SetField(
		Vans::EditorAPI::IGAFEditorAPI& editorAPI,
		const std::string& path,
		Vans::EditorAPI::GAFEditorValue value);

	bool m_IsOpen = false;
	bool m_NeedsRefresh = false;
	bool m_CloseRequested = false;
	bool m_FocusRequested = false;
	bool m_SelectGraphOnOpen = false;
	std::string m_Path;
	std::string m_PendingOpenPath;
	std::string m_BaselineCanonicalJson;
	std::string m_LastError;
	Vans::EditorAPI::GAFEditorDocumentSnapshot m_Document;
	Vans::EditorAPI::GAFSemanticDiffResult m_Diff;
	std::unordered_map<std::string, std::size_t> m_ArraySelection;
	std::string m_MapKeyDraft;
	int m_MapValueType = 0;
	std::vector<std::string> m_TagCatalog;
	std::string m_TagPickerSearch;
	std::string m_AssetPickerSearch;
	bool m_StructuredEditorOpen = false;
	std::string m_StructuredPath;
	Vans::EditorAPI::GAFEditorValueKind m_StructuredKind =
		Vans::EditorAPI::GAFEditorValueKind::Object;
	std::vector<char> m_StructuredBuffer;
	std::vector<Vans::EditorAPI::GAFGraphNodeTypeSnapshot> m_GraphCatalog;
	std::string m_SelectedGraphNode;
	std::string m_GraphConnectOutput;
	std::string m_GraphConnectTarget;
	char m_GraphSearch[128]{};
	float m_GraphPanX = 30.0f;
	float m_GraphPanY = 30.0f;
	float m_GraphZoom = 1.0f;
	std::unordered_map<std::string, std::array<float, 2>> m_GraphDragPositions;
	bool m_GraphPropertyEditorOpen = false;
	std::string m_GraphPropertyNode;
	std::string m_GraphPropertyName;
	Vans::EditorAPI::GAFEditorValueKind m_GraphPropertyKind =
		Vans::EditorAPI::GAFEditorValueKind::Json;
	std::vector<char> m_GraphPropertyBuffer;
};
}
