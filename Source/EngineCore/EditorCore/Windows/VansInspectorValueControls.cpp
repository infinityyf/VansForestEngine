#include "../VansEditorWidgets.h"
#include "VansInspectorValueControls.h"
#include "../../AssetCore/Serialization/VansSerializedPathPattern.h"
#include "../../EngineAPILayer/Public/ParticleDTOs.h"

#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../EngineAPILayer/Public/IAssetEditorAPI.h"
#include "../VansSceneObjectReferenceResolver.h"
#include "imgui.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <utility>

namespace VansGraphics::InspectorControls
{
std::string Lower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

bool MaterialScalarLimits(const std::string& label, const std::string& parentKey,
    float& minValue, float& maxValue, float& speed)
{
    if (Lower(parentKey).find("parameters") == std::string::npos)
        return false;

    const std::string field = Lower(label);
    if (field == "indirectdiffusestrength")
    {
        minValue = 0.0f;
        maxValue = 2.0f;
        speed = 0.01f;
        return true;
    }
    if (field == "ior")
    {
        minValue = 1.0f;
        maxValue = 2.5f;
        speed = 0.01f;
        return true;
    }
    if (field == "scatteringdistance" || field == "subsurfacepower")
    {
        minValue = 0.01f;
        maxValue = 100.0f;
        speed = 0.1f;
        return true;
    }
    if (field == "thickness")
    {
        minValue = 0.0f;
        maxValue = 100.0f;
        speed = 0.1f;
        return true;
    }
    return false;
}

bool ShouldUseFloatControl(const std::string& label, const std::string& parentKey)
{
    const std::string parent = Lower(parentKey);
    const std::string field = Lower(label);
    if (parent.find("parameters") != std::string::npos)
        return field != "refractionmode";
    return false;
}

bool VehicleScalarLimits(const std::string& label, const std::string& componentType,
    float& minValue, float& maxValue, float& speed)
{
    if (Lower(componentType) != "vehicle")
        return false;

    const std::string field = Lower(label);
    if (field == "wheelradius" || field == "wheelhalfwidth")
    {
        minValue = 0.01f;
        maxValue = 2.0f;
        speed = 0.005f;
        return true;
    }
    if (field == "groundclearance" || field == "wheelvisualgroundclearance")
    {
        minValue = -0.5f;
        maxValue = 1.0f;
        speed = 0.005f;
        return true;
    }
    if (field == "suspensiontraveldist")
    {
        minValue = 0.01f;
        maxValue = 2.0f;
        speed = 0.005f;
        return true;
    }
    return false;
}

bool AudioScalarLimits(const std::string& label, const std::string& parentKey,
    float& minValue, float& maxValue, float& speed)
{
    if (Lower(parentKey) != "import settings")
        return false;

    const std::string field = Lower(label);
    if (field == "volume")
    {
        minValue = 0.0f;
        maxValue = 1.0f;
        speed = 0.01f;
        return true;
    }
    if (field == "pitch")
    {
        minValue = 0.01f;
        maxValue = 4.0f;
        speed = 0.01f;
        return true;
    }
    if (field == "referencedistance")
    {
        minValue = 0.01f;
        maxValue = 10000.0f;
        speed = 0.05f;
        return true;
    }
    if (field == "maxdistance")
    {
        minValue = 0.02f;
        maxValue = 10000.0f;
        speed = 0.1f;
        return true;
    }
    if (field == "rolloff")
    {
        minValue = 0.0f;
        maxValue = 8.0f;
        speed = 0.01f;
        return true;
    }
    if (field == "reverbsend")
    {
        minValue = 0.0f;
        maxValue = 1.0f;
        speed = 0.01f;
        return true;
    }
    return false;
}

bool AudioReverbZoneScalarLimits(const std::string& label, const std::string& componentType,
    float& minValue, float& maxValue, float& speed)
{
    const std::string loweredComponent = Lower(componentType);
    if (loweredComponent != "audioreverbzone" && loweredComponent != "audiovolume")
        return false;

    const std::string field = Lower(label);
    if (field == "radius" || field == "fadedistance")
    {
        minValue = field == "radius" ? 0.01f : 0.0f;
        maxValue = 100000.0f;
        speed = 0.05f;
        return true;
    }
    if (field == "wetgain")
    {
        minValue = 0.0f;
        maxValue = 1.0f;
        speed = 0.01f;
        return true;
    }
    if (field == "density" || field == "diffusion" || field == "gain" || field == "gainhf")
    {
        minValue = 0.0f;
        maxValue = 1.0f;
        speed = 0.01f;
        return true;
    }
    if (field == "decaytime")
    {
        minValue = 0.1f;
        maxValue = 20.0f;
        speed = 0.05f;
        return true;
    }
    return false;
}

bool LocalVolumetricFogScalarLimits(const std::string& label,
	const std::string& componentType, float& minValue, float& maxValue, float& speed)
{
	if (Lower(componentType) != "localvolumetricfog")
		return false;

	const std::string field = Lower(label);
	if (field == "visibilitydistancemeters")
	{
		minValue = 0.1f; maxValue = 100000.0f; speed = 0.1f; return true;
	}
	if (field == "anisotropy")
	{
		minValue = -0.95f; maxValue = 0.95f; speed = 0.01f; return true;
	}
	if (field == "edgefadedistancemeters" || field == "distancefadestartmeters" ||
		field == "distancefadeendmeters")
	{
		minValue = 0.0f; maxValue = 1000000.0f; speed = 0.1f; return true;
	}
	if (field == "directlightingscale" || field == "skylightingscale")
	{
		minValue = 0.0f; maxValue = 1000.0f; speed = 0.01f; return true;
	}
	if (field == "influence" || field == "phaseoffset01")
	{
		minValue = 0.0f; maxValue = 1.0f; speed = 0.01f; return true;
	}
	if (field == "speedmeterspersecond")
	{
		minValue = 0.0f; maxValue = 1000.0f; speed = 0.01f; return true;
	}
	if (field == "loopdistancemeters")
	{
		minValue = 0.01f; maxValue = 100000.0f; speed = 0.01f; return true;
	}
	if (field == "lodbias")
	{
		minValue = -16.0f; maxValue = 16.0f; speed = 0.05f; return true;
	}
	return false;
}

namespace
{
const Vans::EditorAPI::ParticleAuthoringField* ParticleAssetField(
    const Vans::EditorAPI::ParticleAuthoringSchemaSnapshot& schema, const std::string& pointer)
{
    const auto offset = pointer.find("/asset/");
    if (offset == std::string::npos) return nullptr;
    const auto path = pointer.substr(offset + 6);
    for (const auto& field : schema.fields)
        if (Vans::MatchSerializedPathPattern(field.pathPattern, path)) return &field;
    return nullptr;
}

}

bool ParticleAssetScalarLimits(const Vans::EditorAPI::ParticleAuthoringSchemaSnapshot& schema,
    const std::string& pointer, float& minimum, float& maximum, float& step)
{
    const auto* field = ParticleAssetField(schema, pointer);
    if (!field || !field->hasLimits) return false;
    minimum = static_cast<float>(field->minimum);
    maximum = static_cast<float>(field->maximum);
    step = static_cast<float>(field->step);
    return true;
}

const std::vector<std::string>* ParticleAssetEnumOptions(
    const Vans::EditorAPI::ParticleAuthoringSchemaSnapshot& schema, const std::string& pointer)
{
    const auto* field = ParticleAssetField(schema, pointer);
    return field && !field->choices.empty() ? &field->choices : nullptr;
}

bool AudioComponentScalarLimits(const std::string& label, const std::string& componentType,
    float& minValue, float& maxValue, float& speed)
{
    if (Lower(componentType) != "audio")
        return false;

    const std::string field = Lower(label);
    if (field == "occlusiongain" || field == "occlusionhighfrequencygain")
    {
        minValue = 0.0f;
        maxValue = 1.0f;
        speed = 0.01f;
        return true;
    }
    if (field == "occlusionattack" || field == "occlusionrelease" ||
        field == "occlusionqueryinterval")
    {
        minValue = 0.001f;
        maxValue = 10.0f;
        speed = 0.005f;
        return true;
    }
    if (field == "occlusionmaxdistance")
    {
        minValue = 0.01f;
        maxValue = 100000.0f;
        speed = 0.1f;
        return true;
    }
    if (field == "occlusionmaterialthickness")
    {
        minValue = 0.0f;
        maxValue = 4.0f;
        speed = 0.01f;
        return true;
    }
    if (field == "coneinnerangle" || field == "coneouterangle")
    {
        minValue = 0.0f;
        maxValue = 360.0f;
        speed = 1.0f;
        return true;
    }
    if (field == "coneoutergain")
    {
        minValue = 0.0f;
        maxValue = 1.0f;
        speed = 0.01f;
        return true;
    }
    if (field == "occlusionmaxqueriesperframe")
    {
        minValue = 1.0f;
        maxValue = 64.0f;
        speed = 1.0f;
        return true;
    }
    return false;
}

bool AudioControlAssetScalarLimits(const std::string& label, const std::string& pointer,
    float& minValue, float& maxValue, float& speed)
{
    const std::string field = Lower(label);
    const std::string path = Lower(pointer);
    if (path.find("/rules/") != std::string::npos)
    {
        if (field == "targetgain")
        {
            minValue = 0.0f;
            maxValue = 1.0f;
            speed = 0.01f;
            return true;
        }
        if (field == "attackseconds" || field == "releaseseconds")
        {
            minValue = 0.0f;
            maxValue = 10.0f;
            speed = 0.01f;
            return true;
        }
    }
    if (path.find("/buses/") != std::string::npos && field == "gain")
    {
        minValue = 0.0f;
        maxValue = 4.0f;
        speed = 0.01f;
        return true;
    }
    if (field == "fadeseconds")
    {
        minValue = 0.0f;
        maxValue = 60.0f;
        speed = 0.01f;
        return true;
    }
    if (path.find("/parameters/") != std::string::npos)
    {
        if (field == "density" || field == "diffusion" || field == "gain" || field == "gainhf")
        {
            minValue = 0.0f;
            maxValue = 1.0f;
            speed = 0.01f;
            return true;
        }
        if (field == "decaytime")
        {
            minValue = 0.1f;
            maxValue = 20.0f;
            speed = 0.05f;
            return true;
        }
    }
    return false;
}

std::string FriendlyLabel(const std::string& key)
{
    if (key.empty()) return "Property";
    std::string label;
    label.reserve(key.size() + 8);
    for (std::size_t i = 0; i < key.size(); ++i)
    {
        const char c = key[i];
        if (c == '_' || c == '-') { label += ' '; continue; }
        if (i > 0 && std::isupper(static_cast<unsigned char>(c)) &&
            !std::isupper(static_cast<unsigned char>(key[i - 1]))) label += ' ';
        label += c;
    }
    label.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(label.front())));
    return label;
}

namespace
{
const char* AssetTypeName(Vans::EditorAPI::AssetType type)
{
    switch (type)
    {
    case Vans::EditorAPI::AssetType::Model: return "Model";
    case Vans::EditorAPI::AssetType::Texture: return "Texture";
	case Vans::EditorAPI::AssetType::IESProfile: return "IES Profile";
    case Vans::EditorAPI::AssetType::Material: return "Material";
    case Vans::EditorAPI::AssetType::Shader: return "Shader";
    case Vans::EditorAPI::AssetType::Audio: return "Audio";
    case Vans::EditorAPI::AssetType::Video: return "Video";
    case Vans::EditorAPI::AssetType::Scene: return "Scene";
    case Vans::EditorAPI::AssetType::Particle: return "Particle";
    case Vans::EditorAPI::AssetType::NavigationMesh: return "Navigation Mesh";
    case Vans::EditorAPI::AssetType::AIBehavior: return "AI Behavior";
    case Vans::EditorAPI::AssetType::AnimationClip: return "Animation Clip";
    case Vans::EditorAPI::AssetType::AnimatorController: return "Animator Controller";
    case Vans::EditorAPI::AssetType::BoneMask: return "Bone Mask";
	case Vans::EditorAPI::AssetType::AnimationRig: return "Animation Rig";
	case Vans::EditorAPI::AssetType::RetargetProfile: return "Retarget Profile";
	case Vans::EditorAPI::AssetType::Timeline: return "Timeline";
	case Vans::EditorAPI::AssetType::ActionDefinition: return "Action Definition";
	case Vans::EditorAPI::AssetType::ActionSet: return "Action Set";
	case Vans::EditorAPI::AssetType::GameplayEffect: return "Gameplay Effect";
	case Vans::EditorAPI::AssetType::GameplayCue: return "Gameplay Cue";
	case Vans::EditorAPI::AssetType::AttributeSet: return "Attribute Set";
	case Vans::EditorAPI::AssetType::TargetingPolicy: return "Targeting Policy";
	case Vans::EditorAPI::AssetType::GameplayTagTree: return "Gameplay Tag Tree";
	case Vans::EditorAPI::AssetType::PayloadSchema: return "Payload Schema";
	case Vans::EditorAPI::AssetType::ActionGraph: return "Action Graph";
	case Vans::EditorAPI::AssetType::CameraRigProfile: return "Camera Rig Profile";
	case Vans::EditorAPI::AssetType::CameraShakeProfile: return "Camera Shake Profile";
	case Vans::EditorAPI::AssetType::DamageProfile: return "Damage Profile";
	case Vans::EditorAPI::AssetType::GAFEditorLayout: return "GAF Editor Layout";
    case Vans::EditorAPI::AssetType::SkinProfile: return "Skin Profile";
    case Vans::EditorAPI::AssetType::PostProcessProfile: return "Post Process Profile";
    case Vans::EditorAPI::AssetType::RagdollProfile: return "Ragdoll Profile";
    case Vans::EditorAPI::AssetType::AudioReverbPreset: return "Audio Reverb Preset";
    case Vans::EditorAPI::AssetType::AudioBusSnapshot: return "Audio Bus Snapshot";
    case Vans::EditorAPI::AssetType::AudioDuckingRules: return "Audio Ducking Rules";
	case Vans::EditorAPI::AssetType::UIScreen: return "UI Screen";
	case Vans::EditorAPI::AssetType::UIComponent: return "UI Component";
	case Vans::EditorAPI::AssetType::UIThemeTokens: return "UI Theme Tokens";
	case Vans::EditorAPI::AssetType::UILocalization: return "UI Localization";
	case Vans::EditorAPI::AssetType::UIXaml: return "UI XAML";
	case Vans::EditorAPI::AssetType::VegetationConfig: return "Vegetation Config";
	case Vans::EditorAPI::AssetType::Terrain: return "Terrain";
    default: return "Asset";
    }
}

}

bool IsColorField(const std::string& key)
{
    const std::string field = Lower(key);
    return field.find("color") != std::string::npos ||
        field.find("albedo") != std::string::npos ||
        field.find("emissive") != std::string::npos || field.find("tint") != std::string::npos;
}

bool IsNormalizedField(const std::string& key)
{
    const std::string field = Lower(key);
    return field == "metallic" || field == "roughness" || field == "ao" ||
        field == "opacity" || field == "alpha" || field == "alphacoverage" ||
        field == "transmission" || field == "subsurfaceamount" ||
        field.find("blend") != std::string::npos;
}

float ReadSerializedFloatOr(const Vans::VansSerializedValue* value, float fallback)
{
    return value && (value->kind == Vans::VansSerializedValue::Kind::Int ||
        value->kind == Vans::VansSerializedValue::Kind::Float)
        ? static_cast<float>(Vans::ReadSerializedNumber(*value))
        : fallback;
}

bool IsSerializedNumericVector(const Vans::VansSerializedValue& value, std::size_t minimum, std::size_t maximum)
{
    return value.kind == Vans::VansSerializedValue::Kind::Array &&
        value.arrayItems.size() >= minimum &&
        value.arrayItems.size() <= maximum &&
        std::all_of(value.arrayItems.begin(), value.arrayItems.end(),
            [](const Vans::VansSerializedValue& item)
            {
                return item.kind == Vans::VansSerializedValue::Kind::Int ||
                    item.kind == Vans::VansSerializedValue::Kind::Float;
            });
}

namespace
{
std::string SerializedValueDisplayString(const Vans::VansSerializedValue& value)
{
    switch (value.kind)
    {
    case Vans::VansSerializedValue::Kind::Null:
        return "None";
    case Vans::VansSerializedValue::Kind::Bool:
        return value.boolValue ? "true" : "false";
    case Vans::VansSerializedValue::Kind::Int:
        return std::to_string(value.intValue);
    case Vans::VansSerializedValue::Kind::Float:
        return std::to_string(value.floatValue);
    case Vans::VansSerializedValue::Kind::String:
        return value.stringValue;
    case Vans::VansSerializedValue::Kind::Array:
    {
        std::string result = "[";
        for (std::size_t index = 0; index < value.arrayItems.size(); ++index)
        {
            if (index > 0)
                result += ", ";
            result += SerializedValueDisplayString(value.arrayItems[index]);
        }
        result += "]";
        return result;
    }
    case Vans::VansSerializedValue::Kind::Object:
        return "{...}";
    }
    return {};
}

}

bool DrawSerializedMaterialParameter(
    const std::string& label,
    Vans::VansSerializedValue& parameter,
    bool readOnly)
{
    if (parameter.kind != Vans::VansSerializedValue::Kind::Object)
        return false;

    Vans::VansSerializedValue* value = Vans::FindObjectField(parameter, "value");
    if (!value)
    {
        if (const Vans::VansSerializedValue* defaultValue = Vans::FindObjectField(parameter, "default"))
        {
            Vans::SetSerializedObjectField(parameter, "value", *defaultValue);
            value = Vans::FindObjectField(parameter, "value");
        }
        if (!value)
            return false;
    }

    const std::string type = Lower(Vans::ReadSerializedStringField(parameter, "type"));
    bool changed = false;
    BeginProperty(label);

    if (readOnly)
    {
        const std::string display = SerializedValueDisplayString(*value);
        ImGui::TextDisabled("%s", display.c_str());
        return false;
    }

    if ((type == "color" || (IsColorField(label) && (type == "vec3" || type == "vec4" || type.empty()))) &&
        IsSerializedNumericVector(*value, 3, 4))
    {
        std::array<float, 4> color{};
        for (std::size_t i = 0; i < value->arrayItems.size(); ++i)
            color[i] = static_cast<float>(Vans::ReadSerializedNumber(value->arrayItems[i]));
        const bool edited = value->arrayItems.size() == 3
            ? ImGui::ColorEdit3("##value", color.data())
            : ImGui::ColorEdit4("##value", color.data());
        if (edited)
        {
            for (std::size_t i = 0; i < value->arrayItems.size(); ++i)
                value->arrayItems[i] = Vans::VansSerializedValue::Float(color[i]);
            changed = true;
        }
    }
    else if (((type == "vec2" || type == "vec3" || type == "vec4") &&
        value->kind == Vans::VansSerializedValue::Kind::Array) ||
        (type.empty() && IsSerializedNumericVector(*value, 2, 4)))
    {
        std::array<float, 4> values{};
        const int count = type == "vec2" ? 2 :
            (type == "vec3" ? 3 :
                (type == "vec4" ? 4 : static_cast<int>(value->arrayItems.size())));
        while (value->arrayItems.size() < static_cast<std::size_t>(count))
            value->arrayItems.push_back(Vans::VansSerializedValue::Float(0.0));
        for (int i = 0; i < count; ++i)
            values[i] = static_cast<float>(Vans::ReadSerializedNumber(value->arrayItems[i]));
        bool edited = false;
        if (count == 2) edited = VansEditorWidgets::VectorProperty("##value", values.data(), 2, 0.01f);
        if (count == 3) edited = VansEditorWidgets::VectorProperty("##value", values.data(), 3, 0.01f);
        if (count == 4) edited = VansEditorWidgets::VectorProperty("##value", values.data(), 4, 0.01f);
        if (edited)
        {
            for (int i = 0; i < count; ++i)
                value->arrayItems[i] = Vans::VansSerializedValue::Float(values[i]);
            changed = true;
        }
    }
    else if (type == "bool" && value->kind == Vans::VansSerializedValue::Kind::Bool)
    {
        bool edited = value->boolValue;
        if (ImGui::Checkbox("##value", &edited))
        {
            *value = Vans::VansSerializedValue::Bool(edited);
            changed = true;
        }
    }
    else if ((type == "int" || type == "uint") && value->kind == Vans::VansSerializedValue::Kind::Int)
    {
        int edited = static_cast<int>(value->intValue);
        if (ImGui::InputInt("##value", &edited))
        {
            *value = Vans::VansSerializedValue::Int(edited);
            changed = true;
        }
    }
    else if (value->kind == Vans::VansSerializedValue::Kind::Int ||
        value->kind == Vans::VansSerializedValue::Kind::Float)
    {
        float edited = static_cast<float>(Vans::ReadSerializedNumber(*value));
        const float minValue = ReadSerializedFloatOr(Vans::FindObjectField(parameter, "min"), 0.0f);
        const float maxValue = ReadSerializedFloatOr(
            Vans::FindObjectField(parameter, "max"),
            IsNormalizedField(label) ? 1.0f : 0.0f);
        if (maxValue > minValue)
        {
            if (ImGui::SliderFloat("##value", &edited, minValue, maxValue, "%.3f"))
            {
                *value = Vans::VansSerializedValue::Float(edited);
                changed = true;
            }
        }
        else if (ImGui::DragFloat("##value", &edited, 0.01f, 0.0f, 0.0f, "%.3f"))
        {
            *value = Vans::VansSerializedValue::Float(edited);
            changed = true;
        }
    }
    else
    {
        const std::string display = SerializedValueDisplayString(*value);
        ImGui::TextDisabled("%s", display.c_str());
    }
    return changed;
}

void BeginProperty(const std::string& label)
{
    VansEditorWidgets::BeginProperty(FriendlyLabel(label));
}

void CopyToImGuiBuffer(char* destination, std::size_t destinationSize, const std::string& source)
{
    if (!destination || destinationSize == 0)
        return;
    const std::size_t copied = std::min(destinationSize - 1, source.size());
    std::memcpy(destination, source.data(), copied);
    destination[copied] = '\0';
}

bool DrawSerializedAssetReference(
    const Vans::EditorAPI::IAssetEditorAPI* api,
    const std::string& label,
    Vans::VansSerializedValue& reference,
    const std::string& pointer,
    const Vans::ObjectReferenceSlotDescriptor& objectSlot)
{
    if (!api)
        return false;

    const Vans::EditorAPI::AssetType expectedType = objectSlot.expectedAssetType;
    const auto assignReferenceHandle = [&](Vans::EditorObjectHandle handle)
    {
        if (handle.assetType == Vans::EditorAPI::AssetType::Unknown)
            handle.assetType = expectedType;

        Vans::ObjectReferenceAssignment assignment = Vans::MakeObjectReferenceAssignment(
            Vans::MakeInspectorDocumentPropertyPath(pointer),
            objectSlot,
            std::move(handle));

        Vans::VansSerializedValue encodedReference;
        if (!Vans::TryEncodeProjectAssetReferenceAssignment(assignment, encodedReference))
            return false;
        reference = std::move(encodedReference);
        return true;
    };
    const auto assignReference = [&](std::string guid, Vans::EditorAPI::AssetType assetType)
    {
        Vans::EditorObjectHandle handle;
        handle.domain = Vans::EditorObjectDomain::ProjectAsset;
        handle.guid = std::move(guid);
        handle.assetType = assetType;
        return assignReferenceHandle(std::move(handle));
    };

    const Vans::EditorObjectHandle currentHandle =
        Vans::ReadObjectReferenceSlotHandle(reference, objectSlot);
    const std::string guidText = currentHandle.guid;

    std::string preview = "None (" + std::string(AssetTypeName(expectedType)) + ")";
    bool missing = false;
    if (!guidText.empty())
    {
		const Vans::EditorAPI::AssetGuidResolution resolved =
			api->ResolveAssetGuid(guidText);
        if (resolved.found)
            preview = resolved.asset.name;
        else
        {
            preview = "Missing: " + guidText.substr(0, 8);
            missing = true;
        }
    }

    BeginProperty(label);
    bool changed = false;
    ImGui::PushID(pointer.c_str());
    if (missing)
        ImGui::PushStyleColor(ImGuiCol_Text, VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Error));
    if (ImGui::BeginCombo("##asset", preview.c_str()))
    {
        static char search[128]{};
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##search", "Search assets...", search, sizeof(search));
        const std::string filter = Lower(search);
        if (ImGui::Selectable("None", guidText.empty()))
        {
            changed |= assignReference("", expectedType);
        }
        Vans::EditorAPI::AssetTypeFilter assetFilter;
        assetFilter.type = expectedType;
        assetFilter.includeUnknown = expectedType == Vans::EditorAPI::AssetType::Unknown;
		const Vans::EditorAPI::IAssetEditorAPI& assetAPI = *api;
		for (const Vans::EditorAPI::AssetEntry& asset : assetAPI.QueryAssets(assetFilter))
        {
            if (!filter.empty() && Lower(asset.name).find(filter) == std::string::npos)
                continue;
            const std::string candidateGuid = asset.guid;
            if (candidateGuid.empty())
                continue;
            const std::string itemLabel = asset.name + "##" + candidateGuid;
            const bool selected = candidateGuid == guidText;
            if (ImGui::Selectable(itemLabel.c_str(), selected))
            {
                changed |= assignReference(candidateGuid, asset.type);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", asset.relativePath.c_str());
        }
        ImGui::EndCombo();
    }
    if (missing)
        ImGui::PopStyleColor();
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(Vans::VansObjectReferenceDragPayloadType))
        {
            Vans::EditorObjectHandle droppedHandle;
            if (Vans::TryDeserializeEditorObjectHandle(payload->Data,
                static_cast<std::size_t>(payload->DataSize), droppedHandle))
            {
                changed |= assignReferenceHandle(std::move(droppedHandle));
            }
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::PopID();
    return changed;
}

bool DrawSerializedEditorObjectReference(
    const Vans::VansSceneDocument* document,
    std::optional<Vans::ObjectReferenceAssignment>& pendingAssignment,
    const std::string& label,
    Vans::VansSerializedValue& reference,
    const std::string& pointer,
    const Vans::ObjectReferenceSlotDescriptor* declaredSlot)
{
    bool changed = false;
    if (declaredSlot &&
        (declaredSlot->expectedDomain == Vans::EditorObjectDomain::SceneEntity ||
            declaredSlot->expectedDomain == Vans::EditorObjectDomain::SceneComponent))
    {
        changed |= Vans::NormalizeObjectReferenceSlotValue(reference, *declaredSlot);
    }
    else if (reference.kind != Vans::VansSerializedValue::Kind::Object)
    {
        return false;
    }

    Vans::ObjectReferenceSlotDescriptor slot;
    if (declaredSlot)
        slot = *declaredSlot;
    else
        slot.storagePolicy = Vans::ObjectReferenceStoragePolicy::EditorObjectReference;

    const Vans::EditorObjectHandle storedHandle =
        Vans::ReadObjectReferenceSlotHandle(reference, slot);
    const Vans::EditorObjectDomain expectedDomain =
        declaredSlot && declaredSlot->expectedDomain != Vans::EditorObjectDomain::Unknown
            ? declaredSlot->expectedDomain
            : storedHandle.domain;
    if (expectedDomain != Vans::EditorObjectDomain::SceneEntity &&
        expectedDomain != Vans::EditorObjectDomain::SceneComponent)
    {
        return false;
    }

    const std::string entityGuid =
        storedHandle.entityGuid.empty() ? storedHandle.guid : storedHandle.entityGuid;
    const std::string componentType = declaredSlot && !declaredSlot->expectedComponentType.empty()
        ? declaredSlot->expectedComponentType
        : storedHandle.componentType;

    slot.expectedDomain = expectedDomain;
    if (!componentType.empty())
        slot.expectedComponentType = componentType;

    auto tryAssignSceneReference = [&](const Vans::EditorObjectHandle& handle)
    {
        const Vans::DocumentPropertyPath targetPath = Vans::MakeInspectorDocumentPropertyPath(pointer);
        Vans::ObjectReferenceAssignment assignment =
            Vans::MakeObjectReferenceAssignment(targetPath, slot, handle);

        Vans::VansSerializedValue encodedReference;
        if (!document ||
            !Vans::TryEncodeSceneDocumentObjectReferenceAssignment(
                *document,
                assignment,
                encodedReference))
        {
            return false;
        }

        reference = std::move(encodedReference);
        if (targetPath.space == Vans::DocumentPropertySpace::Scene)
        {
            pendingAssignment = std::move(assignment);
        }

        return true;
    };

    std::string preview = "None";
    if (document && !entityGuid.empty())
    {
        const Vans::SceneObjectReferenceResolution resolved =
            Vans::ResolveSceneObjectReference(*document, slot, storedHandle);
        if (resolved)
        {
            preview = resolved.entityDisplayName.empty()
                ? entityGuid.substr(0, 8)
                : resolved.entityDisplayName;
            if (expectedDomain == Vans::EditorObjectDomain::SceneComponent)
                preview += " / " + (!resolved.componentDisplayType.empty()
                    ? resolved.componentDisplayType
                    : componentType);
        }
        else if (expectedDomain == Vans::EditorObjectDomain::SceneComponent &&
            !resolved.entityDisplayName.empty())
        {
            preview = resolved.entityDisplayName;
            if (!componentType.empty())
                preview += " / Missing " + componentType;
        }
        else
        {
            preview = "Missing: " + entityGuid.substr(0, 8);
        }
    }

    BeginProperty(label);
    ImGui::PushID(pointer.c_str());
    const ImGuiStyle& style = ImGui::GetStyle();
    const float clearWidth = ImGui::CalcTextSize("Clear").x + style.FramePadding.x * 2.0f;
    const float previewWidth = std::max(1.0f,
        ImGui::GetContentRegionAvail().x - clearWidth - style.ItemInnerSpacing.x);
    ImGui::Button(preview.c_str(), ImVec2(previewWidth, 0.0f));
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(Vans::VansObjectReferenceDragPayloadType))
        {
            Vans::EditorObjectHandle handle;
            if (Vans::TryDeserializeEditorObjectHandle(payload->Data,
                static_cast<std::size_t>(payload->DataSize), handle) &&
                tryAssignSceneReference(handle))
            {
                changed = true;
            }
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear") && document)
    {
        Vans::EditorObjectHandle clearedHandle;
        clearedHandle.domain = expectedDomain;
        clearedHandle.componentType = slot.expectedComponentType;
        changed |= tryAssignSceneReference(clearedHandle);
    }
    ImGui::PopID();
    return changed;
}

}
