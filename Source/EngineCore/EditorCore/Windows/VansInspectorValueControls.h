#pragma once

#include "../../AuthoringCore/VansEditorObjectReference.h"

#include <cstddef>
#include <optional>
#include <string>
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
bool AudioComponentScalarLimits(const std::string& label, const std::string& componentType,
    float& minValue, float& maxValue, float& speed);
bool AudioControlAssetScalarLimits(const std::string& label, const std::string& pointer,
    float& minValue, float& maxValue, float& speed);

std::string FriendlyLabel(const std::string& key);
bool IsColorField(const std::string& key);
bool IsNormalizedField(const std::string& key);
float ReadSerializedFloatOr(const Vans::VansSerializedValue* value, float fallback);
bool IsSerializedNumericVector(const Vans::VansSerializedValue& value, std::size_t minimum, std::size_t maximum);
void BeginProperty(const std::string& label);
void CopyToImGuiBuffer(char* destination, std::size_t destinationSize, const std::string& source);
bool DrawSerializedMaterialParameter(const std::string& label, Vans::VansSerializedValue& parameter, bool readOnly);

// 控件只编辑调用方草稿；文档提交、历史与当前选择继续由 Inspector 持有。
bool DrawSerializedAssetReference(const Vans::EditorAPI::IAssetEditorAPI* api,
    const std::string& label, Vans::VansSerializedValue& reference,
    const std::string& pointer, const Vans::ObjectReferenceSlotDescriptor& slot);
bool DrawSerializedEditorObjectReference(const Vans::VansSceneDocument* document,
    std::optional<Vans::ObjectReferenceAssignment>& pendingAssignment,
    const std::string& label, Vans::VansSerializedValue& reference, const std::string& pointer,
    const Vans::ObjectReferenceSlotDescriptor* declaredSlot = nullptr);
}
