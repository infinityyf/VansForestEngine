#pragma once

#include "../AssetCore/VansAssetDocument.h"
#include "VansAuthoringHistory.h"
#include "VansEditorObjectReference.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace Vans
{
struct AssetDocumentEditResult
{
    bool success = false;
    std::string message;
    bool preparing = false;
    bool conflict = false;
    // A committed document edit can succeed while its runtime publication is rejected.
    std::string previewError;

    explicit operator bool() const { return success; }
};

// nullopt keeps the ordinary synchronous authoring operation.
using VansPrepareAssetDocumentEdit = std::function<std::optional<AssetDocumentEditResult>(
    const std::filesystem::path&, const VansSerializedValue&, const VansSerializedValue&,
    VansAuthoringPublication)>;

class VansAssetDocumentEditService
{
public:
	// Replaces one complete authoring document as a single undoable command.
	// Typed editors pass the state used to decode their draft. Validation and history stay separate.
	static AssetDocumentEditResult ReplaceRoot(
		VansAssetDocument& document,
		VansSerializedValue value,
		std::optional<VansAssetDocumentStateId> expectedState = {}, const VansPrepareAssetDocumentEdit& prepare = {});
	// Records a sidecar/binary edit that has already been applied. Undo and redo
	// callbacks restore the external payload while the document state id keeps
	// save/discard semantics unified with ordinary JSON property edits.
	static AssetDocumentEditResult RecordExternalEdit(
		VansAssetDocument& document,
		std::function<bool()> undo,
		std::function<bool()> redo);
	// 将映射定义和伴随像素作为同一个历史操作恢复。
	static AssetDocumentEditResult RecordExternalEdit(
		VansAssetDocument& document, VansSerializedValue root,
		std::function<bool()> undo, std::function<bool()> redo);

    static AssetDocumentEditResult Set(
        VansAssetDocument& document,
        const DocumentPropertyPath& path,
        VansSerializedValue value, const VansPrepareAssetDocumentEdit& prepare = {});

    static AssetDocumentEditResult SetAndAssignObjectReference(
        VansAssetDocument& document,
        const DocumentPropertyPath& path,
        VansSerializedValue value,
        const ObjectReferenceAssignment& assignment, const VansPrepareAssetDocumentEdit& prepare = {});

    static AssetDocumentEditResult AssignObjectReference(
        VansAssetDocument& document,
        const ObjectReferenceAssignment& assignment);

    static bool CanUndo(const VansAssetDocument& document);
    static bool CanRedo(const VansAssetDocument& document);
	static VansAuthoringHistorySnapshot HistorySnapshot(const VansAssetDocument& document);
    static AssetDocumentEditResult Undo(VansAssetDocument& document, const VansPrepareAssetDocumentEdit& prepare = {});
    static AssetDocumentEditResult Redo(VansAssetDocument& document, const VansPrepareAssetDocumentEdit& prepare = {});
	// Undo all edits after the last adopted save and drop their history. This is
	// the shared-document implementation of an explicit editor Discard action.
	static AssetDocumentEditResult RevertToSaved(VansAssetDocument& document);
    static void ClearHistory(const VansAssetDocument& document);
    static void ClearAllHistories();

private:
    static AssetDocumentEditResult Set(
        VansAssetDocument& document,
        const std::string& propertyPointer,
        VansSerializedValue value, const VansPrepareAssetDocumentEdit& prepare = {});
};
}
