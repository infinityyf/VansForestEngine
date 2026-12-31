#include "../VansEditorWidgets.h"
#include "../VansEditorAssetIconCatalog.h"
#include "VansInspectorValueControls.h"
#include "../../AssetCore/Serialization/VansSerializedPathPattern.h"
#include "../../EngineAPILayer/Public/ParticleDTOs.h"

#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../EngineAPILayer/Public/IAssetEditorAPI.h"
#include "../VansSceneObjectReferenceResolver.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"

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

bool VolumeScalarLimits(const std::string& label,
	const std::string& componentType, float& minValue, float& maxValue, float& speed)
{
	const auto type = Lower(componentType);
	if (type != "localvolumetricfog" && type != "sparsevolume") return false;
	const std::string field = Lower(label);
	if (type == "sparsevolume")
	{
		speed = .01f;
		if (field == "timeseconds") { minValue = -1.e6f; maxValue = 1.e6f; speed = .005f; }
		else if (field == "playbackrate") { minValue = -64.f; maxValue = 64.f; }
		else if (field == "stepvoxels") { minValue = .25f; maxValue = 4.f; }
		else if (field == "extinctionpermeter") { minValue = 0.f; maxValue = 1000.f; }
		else if (field == "emissionpower") { minValue = .1f; maxValue = 8.f; }
		else if (field == "anisotropy") { minValue = -.95f; maxValue = .95f; }
		else return false;
		return true;
	}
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
	if (field == "noisescalemeters")
	{
		minValue = 0.01f; maxValue = 1000.f; speed = .01f; return true;
	}
	if (field == "rollspeed")
	{
		minValue = -20.f; maxValue = 20.f; speed = .01f; return true;
	}
	if (field == "influence" || field == "phaseoffset01" || field == "noisestrength")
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

void ShowAssetReferencePath(const std::string& path)
{
    const auto& viewport = *ImGui::GetWindowViewport();
    const auto& style = ImGui::GetStyle();
    const float availableWidth = viewport.Size.x - (style.WindowPadding.x + style.DisplaySafeAreaPadding.x) * 2.0f;
    const float textWidth = std::max(1.0f, std::min(ImGui::GetFontSize() * 32.0f, availableWidth));
    ImGui::SetNextWindowViewport(viewport.ID);
    if (ImGui::BeginTooltip())
    {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textWidth);
        ImGui::TextUnformatted(path.c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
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

bool ParticleAssetIsTextureReference(const Vans::EditorAPI::ParticleAuthoringSchemaSnapshot& schema,
    const std::string& pointer)
{
    const auto* field = ParticleAssetField(schema, pointer);
    return field && field->textureReference;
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
    const std::string& assetType, float& minValue, float& maxValue, float& speed)
{
    const std::string field = Lower(label);
    const std::string path = Lower(pointer);
    if (assetType == "AudioDuckingRules" && path.rfind("/asset/rules/", 0) == 0)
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
    if (assetType == "AudioBusSnapshot" && path.rfind("/asset/buses/", 0) == 0 && field == "gain")
    {
        minValue = 0.0f;
        maxValue = 4.0f;
        speed = 0.01f;
        return true;
    }
    if (assetType == "AudioBusSnapshot" && path == "/asset/fadeseconds")
    {
        minValue = 0.0f;
        maxValue = 60.0f;
        speed = 0.01f;
        return true;
    }
    if (assetType == "AudioReverbPreset")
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
    if (key == "sceneDirectScale") return u8"场景直射贡献";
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
    case Vans::EditorAPI::AssetType::SparseVolume: return "SparseVolume";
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
        field == "transmission" || field == "subsurfaceamount" || field == "scenedirectscale" ||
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

namespace
{
using Value = Vans::VansSerializedValue;
using Kind = Value::Kind;

constexpr std::array<std::pair<Kind, const char*>, 4> UITokenKinds{{
    {Kind::String, "Text"}, {Kind::Bool, "Boolean"}, {Kind::Int, "Integer"}, {Kind::Float, "Number"}
}};

Value DefaultUITokenValue(Kind kind)
{
    switch (kind)
    {
    case Kind::Bool: return Value::Bool(false);
    case Kind::Int: return Value::Int(0);
    case Kind::Float: return Value::Float(0.0);
    default: return Value::String({});
    }
}

bool DrawUIScalarType(Value& value, const char* untypedLabel, bool allowNone = false)
{
    const auto type = std::find_if(UITokenKinds.begin(), UITokenKinds.end(),
        [&](const auto& option) { return option.first == value.kind; });
    return VansEditorWidgets::CompactPropertyRow("Type", [&]
    {
        if (!ImGui::BeginCombo("##type", type == UITokenKinds.end() ? untypedLabel : type->second))
            return false;
        bool changed = false;
        if (allowNone && ImGui::Selectable("None", value.kind == Kind::Null) && value.kind != Kind::Null)
        {
            value = Value::Null();
            changed = true;
        }
        for (const auto& [kind, label] : UITokenKinds)
        {
            if (ImGui::Selectable(label, value.kind == kind) && value.kind != kind)
            {
                value = DefaultUITokenValue(kind);
                changed = true;
            }
        }
        ImGui::EndCombo();
        return changed;
    });
}

bool DrawUIResourceValue(Value& value)
{
    ImGui::SetNextItemWidth(-1.0f);
    switch (value.kind)
    {
    case Kind::String:
    {
        std::string edited = value.stringValue;
        if (!ImGui::InputTextMultiline("##value", &edited,
            ImVec2(-1.0f, ImGui::GetFrameHeight() + ImGui::GetTextLineHeight()),
            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CtrlEnterForNewLine) ||
            edited == value.stringValue)
            return false;
        value.stringValue = std::move(edited);
        return true;
    }
    case Kind::Bool:
        return ImGui::Checkbox("##value", &value.boolValue);
    case Kind::Int:
        return ImGui::InputScalar("##value", ImGuiDataType_S64, &value.intValue, nullptr, nullptr,
            "%lld", ImGuiInputTextFlags_EnterReturnsTrue);
    case Kind::Float:
        return ImGui::InputDouble("##value", &value.floatValue, 0.0, 0.0, "%.17g",
            ImGuiInputTextFlags_EnterReturnsTrue);
    default:
        ImGui::TextDisabled("Unsupported value type");
        return false;
    }
}

bool DrawUIResourceKeyPopup(Value& entries, UIResourceKeyDraft& draft)
{
    if (!ImGui::IsPopupOpen("Entry key"))
        return false;

    VansEditorWidgets::PrepareCompactPopup(true);
    if (!ImGui::BeginPopup("Entry key"))
        return false;

    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(-1.0f);
    const bool submitted = ImGui::InputTextWithHint("##key", "Key", &draft.key,
        ImGuiInputTextFlags_EnterReturnsTrue);
    const bool apply = VansEditorWidgets::PrimaryButton(draft.originalKey ? "Rename" : "Add");
    const auto original = draft.originalKey
        ? std::find_if(entries.objectFields.begin(), entries.objectFields.end(), [&](const auto& field)
            {
                return field.first == *draft.originalKey;
            })
        : entries.objectFields.end();
    bool changed = false;
    if (submitted || apply)
    {
        if (draft.key.empty())
            draft.error = "Enter a key.";
        else if (draft.originalKey && original == entries.objectFields.end())
            draft.error = "The entry no longer exists.";
        else if (original != entries.objectFields.end() && draft.key == original->first)
            ImGui::CloseCurrentPopup();
        else if (Vans::FindObjectField(entries, draft.key))
            draft.error = "That key is already in use.";
        else
        {
            if (original == entries.objectFields.end())
                entries.objectFields.emplace_back(draft.key, Value::String({}));
            else
                original->first = draft.key;
            changed = true;
            ImGui::CloseCurrentPopup();
        }
    }
    if (!changed && original != entries.objectFields.end())
    {
        ImGui::SameLine();
        if (ImGui::Button("Remove"))
        {
            entries.objectFields.erase(original);
            changed = true;
            ImGui::CloseCurrentPopup();
        }
    }

    if (!draft.error.empty())
        ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error), "%s", draft.error.c_str());
    ImGui::EndPopup();
    return changed;
}
}

bool DrawUIComponentDefault(Value& value)
{
    VansEditorWidgets::GroupHeader("Default value");
    bool changed = DrawUIScalarType(value, "None", true);
    if (value.kind != Kind::Null)
        changed |= DrawUIResourceValue(value);
    return changed;
}

bool DrawUIResourceEntries(const char* section, Value& entries, bool themeTokens,
    std::string_view query, UIResourceKeyDraft& keyDraft)
{
    ImGui::PushID(section);
    if (!VansEditorWidgets::SectionHeader(section, ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::PopID();
        return false;
    }

    if (entries.kind != Kind::Object)
    {
        ImGui::TextDisabled("Expected key/value entries.");
        const bool reset = ImGui::Button("Replace with empty group");
        if (reset)
            entries = Value::Object({});
        ImGui::PopID();
        return reset;
    }

    std::optional<std::string> editKey;
    bool changed = false;
    for (std::size_t i = 0; i < entries.objectFields.size(); ++i)
    {
        auto& [key, value] = entries.objectFields[i];
        if (Lower(key).find(query) == std::string::npos)
            continue;
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::SmallButton("Key..."))
            editKey = key;
        ImGui::SameLine();
        ImGui::TextWrapped("%s", key.c_str());

        if (themeTokens)
            changed |= DrawUIScalarType(value, "Unsupported");
        if (themeTokens || value.kind == Kind::String)
            changed |= DrawUIResourceValue(value);
        else if (ImGui::Button("Replace with text"))
        {
            value = Value::String({});
            changed = true;
        }

        ImGui::Separator();
        ImGui::PopID();
    }

    const bool add = ImGui::Button(themeTokens ? "Add token" : "Add string");
    if (editKey || add)
    {
        keyDraft = {editKey, editKey.value_or(std::string{}), {}};
        ImGui::OpenPopup("Entry key");
    }
    changed |= DrawUIResourceKeyPopup(entries, keyDraft);
    ImGui::PopID();
    return changed;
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
    const Vans::ObjectReferenceSlotDescriptor& objectSlot,
    std::string& search)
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
    const std::string& guidText = currentHandle.guid;

    std::string preview = "None (" + std::string(AssetTypeName(expectedType)) + ")";
    std::string previewPath;
    bool missing = false;
    if (!guidText.empty())
    {
		const Vans::EditorAPI::AssetGuidResolution resolved =
			api->ResolveAssetGuid(guidText);
        if (resolved.found)
        {
            preview = resolved.asset.name;
            previewPath = resolved.asset.relativePath;
            if (expectedType != Vans::EditorAPI::AssetType::Unknown && resolved.asset.type != expectedType)
            {
                preview = "Wrong type: " + preview;
                missing = true;
            }
        }
        else
        {
            preview = "Missing: " + guidText.substr(0, 8);
            missing = true;
        }
    }

    BeginProperty(label);
    bool changed = false;
    ImGui::PushID(pointer.c_str());
    const bool disabled = (ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
    const auto& viewport = *ImGui::GetWindowViewport();
    const auto& style = ImGui::GetStyle();
    const float width = ImGui::CalcItemWidth();
    const float frameY = ImGui::GetCursorScreenPos().y;
    const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
    const float controlsHeight = ImGui::GetFrameHeightWithSpacing() + rowHeight + style.WindowPadding.y * 2.0f;
    const float roomAbove = frameY - viewport.Pos.y - style.DisplaySafeAreaPadding.y;
    const float roomBelow = viewport.Pos.y + viewport.Size.y -
        frameY - ImGui::GetFrameHeight() - style.DisplaySafeAreaPadding.y;
    const float listHeightBudget = std::clamp(std::max(roomAbove, roomBelow) - controlsHeight,
        rowHeight, rowHeight * 9.0f);
    // Keep this combo in the Inspector's native viewport. Its longest result must
    // not size the popup or cause ImGui to create a second platform window.
    ImGui::SetNextWindowViewport(viewport.ID);
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f),
        ImVec2(width, controlsHeight + listHeightBudget));
    if (missing)
        ImGui::PushStyleColor(ImGuiCol_Text, VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Error));
    const bool open = ImGui::BeginCombo("##asset", preview.c_str());
    if (open)
    {
        if (missing)
            ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Text));
        if (ImGui::IsWindowAppearing())
        {
            search.clear();
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-1.0f);
        const bool queryChanged = ImGui::InputTextWithHint("##search", u8"搜索资源…", &search,
            ImGuiInputTextFlags_EscapeClearsAll);
        const std::string filter = Lower(search);
        if (ImGui::Selectable(u8"清除引用###None", guidText.empty(), ImGuiSelectableFlags_NoAutoClosePopups))
        {
            changed = !guidText.empty() && assignReference("", expectedType);
            ImGui::CloseCurrentPopup();
        }
        Vans::EditorAPI::AssetTypeFilter assetFilter;
        assetFilter.type = expectedType;
        assetFilter.includeUnknown = expectedType == Vans::EditorAPI::AssetType::Unknown;
        const auto assets = api->QueryAssets(assetFilter);
        std::vector<const Vans::EditorAPI::AssetEntry*> matches;
        matches.reserve(assets.size());
        for (const auto& asset : assets)
        {
            if (!asset.guid.empty() && (filter.empty() || Lower(asset.name).find(filter) != std::string::npos ||
                Lower(asset.relativePath).find(filter) != std::string::npos))
                matches.push_back(&asset);
        }
        if (matches.empty())
            ImGui::TextDisabled(u8"没有匹配的资源");
        else
        {
            const float listHeight = std::min(listHeightBudget, rowHeight * static_cast<float>(matches.size()));
            if (ImGui::BeginChild("##matches", ImVec2(0.0f, listHeight), ImGuiChildFlags_None,
                ImGuiWindowFlags_NoSavedSettings))
            {
                if (queryChanged || ImGui::IsWindowAppearing())
                    ImGui::SetScrollY(0.0f);
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(matches.size()), rowHeight);
                while (clipper.Step())
                {
                    for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
                    {
                        const auto& asset = *matches[static_cast<std::size_t>(index)];
                        ImGui::PushID(asset.guid.c_str());
                        const ImVec2 origin = ImGui::GetCursorScreenPos();
                        const bool selected = asset.guid == guidText;
                        if (ImGui::Selectable("##assetChoice", selected, ImGuiSelectableFlags_NoAutoClosePopups,
                            ImVec2(0.0f, ImGui::GetTextLineHeight())))
                        {
                            changed = !selected && assignReference(asset.guid, asset.type);
                            ImGui::CloseCurrentPopup();
                        }
                        if (ImGui::IsItemVisible())
                        {
                            const float iconSize = ImGui::GetTextLineHeight();
                            VansEditorAssetIconCatalog::Draw(asset.type, origin, iconSize);
                            const ImVec2 textStart(origin.x + iconSize + style.ItemInnerSpacing.x, origin.y);
                            const ImVec2 textEnd(ImGui::GetItemRectMax().x - style.ItemInnerSpacing.x,
                                origin.y + iconSize);
                            if (textEnd.x > textStart.x)
                                ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), textStart, textEnd,
                                    textEnd.x, textEnd.x, asset.name.data(), asset.name.data() + asset.name.size(), nullptr);
                        }
                        if (ImGui::IsItemHovered())
                            ShowAssetReferencePath(asset.relativePath.empty() ? asset.name : asset.relativePath);
                        ImGui::PopID();
                    }
                }
            }
            ImGui::EndChild();
        }
        if (missing)
            ImGui::PopStyleColor();
        ImGui::EndCombo();
    }
    if (missing)
        ImGui::PopStyleColor();
    if (!open && !previewPath.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ShowAssetReferencePath(previewPath);
    if (!open && !disabled && ImGui::BeginDragDropTarget())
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

bool DrawUIAssetReferences(const Vans::EditorAPI::IAssetEditorAPI* api,
    const std::string& label, Value& references, const std::string& pointer,
    Vans::EditorAPI::AssetType expectedType, std::string& search)
{
    ImGui::PushID(pointer.c_str());
    bool changed = false;
    if (VansEditorWidgets::SectionHeader(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (references.kind != Kind::Array)
        {
            ImGui::TextDisabled("Expected a list of asset references.");
            if (ImGui::Button("Replace with empty list"))
            {
                references = Value::Array({});
                changed = true;
            }
        }
        else
        {
            const Vans::ObjectReferenceSlotDescriptor slot{
                Vans::EditorObjectDomain::ProjectAsset, expectedType, {},
                Vans::ObjectReferenceStoragePolicy::GuidObject
            };
            for (std::size_t i = 0; i < references.arrayItems.size(); ++i)
            {
                auto& item = references.arrayItems[i];
                if (!DrawSerializedAssetReference(api, "Asset " + std::to_string(i + 1), item,
                    pointer + "/" + std::to_string(i), slot, search))
                    continue;
                if (Vans::ReadSerializedStringField(item, "guid").empty())
                    references.arrayItems.erase(references.arrayItems.begin() + i);
                changed = true;
                break;
            }
            auto candidate = Value::Object({});
            if (!changed && DrawSerializedAssetReference(api, "Add reference", candidate,
                pointer + "/" + std::to_string(references.arrayItems.size()), slot, search))
            {
                references.arrayItems.push_back(std::move(candidate));
                changed = true;
            }
        }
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
    const Vans::ObjectReferenceSlotDescriptor* declaredSlot, bool readOnly)
{
    bool changed = false;
    auto displayReference = reference;
    if (declaredSlot &&
        (declaredSlot->expectedDomain == Vans::EditorObjectDomain::SceneEntity ||
            declaredSlot->expectedDomain == Vans::EditorObjectDomain::SceneComponent))
    {
        Vans::NormalizeObjectReferenceSlotValue(displayReference, *declaredSlot);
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
        Vans::ReadObjectReferenceSlotHandle(displayReference, slot);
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
    if (readOnly)
    {
        ImGui::TextDisabled("%s", preview.c_str());
        return false;
    }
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
