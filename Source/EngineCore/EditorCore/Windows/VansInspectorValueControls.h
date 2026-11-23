#pragma once

#include "../../AuthoringCore/VansEditorObjectReference.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Vans { class VansSceneDocument; }
namespace Vans::EditorAPI { class IAssetEditorAPI; struct ParticleAuthoringSchemaSnapshot; }

namespace VansGraphics::InspectorControls
{
std::string Lower(std::string value);
bool MaterialScalarLimits(const std::string& label, const std::string& parentKey,
    float& minValue, float& maxValue, float& speed);
bool ShouldUseFloatControl(const std::string& label, const std::string& parentKey);
bool VehicleScalarLimits(const std::string& label, const std::string& componentType,
    float& minValue, float& maxValue, float& speed);
bool AudioScalarLimits(const std::string& label, const std::string& parentKey,
    float& minValue, float& maxValue, float& speed);
bool AudioReverbZoneScalarLimits(const std::string& label, const std::string& componentType,
    float& minValue, float& maxValue, float& speed);
bool LocalVolumetricFogScalarLimits(const std::string& label,
	const std::string& componentType, float& minValue, float& maxValue, float& speed);
bool ParticleAssetScalarLimits(const Vans::EditorAPI::ParticleAuthoringSchemaSnapshot& schema,
    const std::string& pointer, float& minimum, float& maximum, float& step);
const std::vector<std::string>* ParticleAssetEnumOptions(
    const Vans::EditorAPI::ParticleAuthoringSchemaSnapshot& schema, const std::string& pointer);
bool ParticleAssetIsTextureReference(const Vans::EditorAPI::ParticleAuthoringSchemaSnapshot& schema,
    const std::string& pointer);
bool AudioComponentScalarLimits(const std::string& label, const std::string& componentType,
    float& minValue, float& maxValue, float& speed);
bool AudioControlAssetScalarLimits(const std::string& label, const std::string& pointer,
    const std::string& assetType, float& minValue, float& maxValue, float& speed);

std::string FriendlyLabel(const std::string& key);
bool IsColorField(const std::string& key);
bool IsNormalizedField(const std::string& key);
float ReadSerializedFloatOr(const Vans::VansSerializedValue* value, float fallback);
bool IsSerializedNumericVector(const Vans::VansSerializedValue& value, std::size_t minimum, std::size_t maximum);
void BeginProperty(const std::string& label);
void CopyToImGuiBuffer(char* destination, std::size_t destinationSize, const std::string& source);
struct UIResourceKeyDraft
{
    std::optional<std::string> originalKey;
    std::string key;
    std::string error;
};

// Mutates the Inspector's value draft. The caller owns document history and save.
bool DrawUIComponentDefault(Vans::VansSerializedValue& value);
bool DrawUIResourceEntries(const char* section, Vans::VansSerializedValue& entries,
    bool themeTokens, std::string_view query, UIResourceKeyDraft& keyDraft);
bool DrawSerializedMaterialParameter(const std::string& label, Vans::VansSerializedValue& parameter, bool readOnly);

// 控件只编辑调用方草稿；文档提交、历史与当前选择继续由 Inspector 持有。
bool DrawSerializedAssetReference(const Vans::EditorAPI::IAssetEditorAPI* api,
    const std::string& label, Vans::VansSerializedValue& reference,
    const std::string& pointer, const Vans::ObjectReferenceSlotDescriptor& slot, std::string& search);
bool DrawUIAssetReferences(const Vans::EditorAPI::IAssetEditorAPI* api,
    const std::string& label, Vans::VansSerializedValue& references, const std::string& pointer,
    Vans::EditorAPI::AssetType expectedType, std::string& search);
bool DrawSerializedEditorObjectReference(const Vans::VansSceneDocument* document,
    std::optional<Vans::ObjectReferenceAssignment>& pendingAssignment,
    const std::string& label, Vans::VansSerializedValue& reference, const std::string& pointer,
    const Vans::ObjectReferenceSlotDescriptor* declaredSlot = nullptr, bool readOnly = false);
}
