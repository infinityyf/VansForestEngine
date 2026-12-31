#include "../../AssetCore/VansBuiltInAssetCatalog.h"
#include "../../AssetCore/VansSurfaceTemplate.h"
#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "VansInspectorWindow.h"
#include "VansInspectorValueControls.h"
#include "VansParticleAuthoringControls.h"
#include "VansParticleGraphEditor.h"

#include "../../AuthoringCore/VansAssetDocumentEditService.h"
#include "../../AuthoringCore/VansAssetDocumentRegistry.h"
#include "../VansEditorAssetSaveService.h"
#include "../VansAssetDocumentTypeRegistry.h"
#include "../VansEditorMaterialSchemaService.h"
#include "../../AuthoringCore/VansEditorObjectReference.h"
#include "../VansEditorPropertyDescriptorRegistry.h"
#include "../VansEditorSelectionService.h"
#include "../VansEditorRuntimePreviewProjector.h"
#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IParticleEditorAPI.h"
#include "../../EngineAPILayer/Public/INavigationEditorAPI.h"
#include "../../EngineAPILayer/Public/IAnimationEditorAPI.h"
#include "../../EngineAPILayer/Public/IAssetAuthoringEditorAPI.h"
#include "../../EngineAPILayer/Public/IRuntimeSceneEditorAPI.h"
#include "../../EngineAPILayer/Public/ISceneInteractionEditorAPI.h"
#include "../../EngineAPILayer/Public/IAssetEditorAPI.h"
#include "../VansSceneEditService.h"
#include "../VansSceneObjectReferenceResolver.h"
#include "../../EngineAPILayer/Public/IAudioPreviewSession.h"
#include "../../AudioCore/VansAudioBusSnapshotAsset.h"
#include "../../AudioCore/VansAudioDuckingRulesAsset.h"
#include "../../AudioCore/VansAudioReverbPresetAsset.h"
#include "../../AssetCore/VansAssetGuid.h"
#include "../../AssetCore/VansAssetDatabase.h"
#include "../../AssetCore/VansRenderPassAsset.h"
#include "../../AssetCore/VansTextureResidentMip.h"
#include "../../AssetCore/VansTextureImportSettings.h"
#include "../../AssetCore/VansTextureUsage.h"
#include "../../MaterialCore/VansClothMaterialParameters.h"
#include "../../AssetCore/VansMaterialAuthoringAsset.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../AssetCore/Serialization/VansSerializedObjectReference.h"
#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../GameplayActionSchema/VansGameplayAssetSchema.h"
#include "../../GameplayActionSchema/VansGameplayActionHostAuthoring.h"
#include "../../SceneCore/VansSceneDocument.h"
#include "../../SceneCore/VansSceneLocalVolumetricFogComponentConfig.h"
#include "../../SceneCore/VansSceneParentReference.h"
#include "../../SceneCore/VansComponentTypeCatalog.h"
#include "../../ScriptCore/VansLuaScriptInspectorService.h"
#include "../../Util/VansLog.h"

#include "imgui.h"
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"
#include <nlohmann/json.hpp>
#include <stb_image.h>
#include "../../IOCore/VansReadFile.h"
#define GLM_ENABLE_EXPERIMENTAL
#include <../../GLM/glm.hpp>
#include <../../GLM/gtc/quaternion.hpp>
#include <../../GLM/gtx/quaternion.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <optional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace VansGraphics
{
using namespace InspectorControls;

namespace
{
std::string EscapePointerToken(const std::string& token)
{
    std::string result;
    for (const char c : token)
    {
        if (c == '~') result += "~0";
        else if (c == '/') result += "~1";
        else result += c;
    }
    return result;
}

const char* TransformFieldCaption(const std::string& field)
{
    if (field == "position") return u8"位置 (Position)";
    if (field == "rotation") return u8"旋转 (Rotation)";
    if (field == "scale") return u8"缩放 (Scale)";
    return nullptr;
}

bool MatchesPropertyLabel(const std::string& label, std::string_view query)
{
    if (query.empty())
        return true;
    if (label.empty())
        return false;
    if (Lower(label).find(query) != std::string::npos ||
        Lower(FriendlyLabel(label)).find(query) != std::string::npos)
        return true;
    const char* caption = TransformFieldCaption(label);
    return caption && Lower(caption).find(query) != std::string::npos;
}

std::string CollectionEntryLabel(const std::string& collection,
    const Vans::VansSerializedValue& value, std::size_t index)
{
    const char* field = "module";
    if (collection == "emitters" || collection == "sockets" || collection == "virtualBones")
        field = "name";
    else if (collection == "chains" || collection == "goals" || collection == "contacts" ||
        collection == "rotationDistributions" || collection == "limbMappings")
        field = "id";
    else if (collection == "jointLimits" || collection == "controlBones")
        field = "bone";
    else if (collection == "boneMappings")
        field = "targetBone";
    else if (collection == "bodies")
        field = "bone_name";
    else if (collection == "joints")
        field = "child_bone_name";
    else if (collection == "buses")
        field = "bus";
    else if (collection == "rules")
    {
        const auto trigger = Vans::ReadSerializedStringField(value, "triggerBus");
        const auto target = Vans::ReadSerializedStringField(value, "targetBus");
        if (!trigger.empty() && !target.empty())
            return trigger + " > " + target;
    }
    if (collection == "disabled_collision_pairs" && value.arrayItems.size() == 2 &&
        value.arrayItems[0].kind == Vans::VansSerializedValue::Kind::String &&
        value.arrayItems[1].kind == Vans::VansSerializedValue::Kind::String)
        return value.arrayItems[0].stringValue + " / " + value.arrayItems[1].stringValue;
    const std::string name = Vans::ReadSerializedStringField(value, field);
    return name.empty() ? "Element " + std::to_string(index) : name;
}

std::string_view AudioDocumentType(Vans::VansAssetType type)
{
    switch (type)
    {
    case Vans::VansAssetType::AudioBusSnapshot: return "AudioBusSnapshot";
    case Vans::VansAssetType::AudioDuckingRules: return "AudioDuckingRules";
    case Vans::VansAssetType::AudioReverbPreset: return "AudioReverbPreset";
    default: return {};
    }
}

bool IsAudioMixAsset(std::string_view type)
{
    return type == "AudioBusSnapshot" || type == "AudioDuckingRules";
}

constexpr std::array<const char*, 3> AudioSnapshotOverrideFields{
    "muted", "soloed", "lowpassHighFrequencyGain"
};

bool MatchesAudioSnapshotOverride(std::string_view query)
{
    return std::any_of(AudioSnapshotOverrideFields.begin(), AudioSnapshotOverrideFields.end(),
        [query](const char* field) { return MatchesPropertyLabel(field, query); });
}

bool MatchesSerializedProperty(const std::string& label,
    const Vans::VansSerializedValue& value, std::string_view query, bool audioSnapshot = false)
{
    if (MatchesPropertyLabel(label, query))
        return true;

    using Kind = Vans::VansSerializedValue::Kind;
    if (value.kind == Kind::Object && !Vans::FindObjectField(value, "domain"))
    {
        return std::any_of(value.objectFields.begin(), value.objectFields.end(),
            [query, audioSnapshot](const auto& field)
            {
                return MatchesSerializedProperty(field.first, field.second, query, audioSnapshot);
            });
    }
    if (value.kind == Kind::Array)
    {
        if (audioSnapshot && label == "buses" && !value.arrayItems.empty() && MatchesAudioSnapshotOverride(query))
            return true;
        // Numeric data has no field names. A property array is traversed only
        // through object/array entries, using their displayed labels.
        for (std::size_t index = 0; index < value.arrayItems.size(); ++index)
        {
            const auto& entry = value.arrayItems[index];
            if ((entry.kind == Kind::Object || entry.kind == Kind::Array) &&
                MatchesSerializedProperty(CollectionEntryLabel(label, entry, index), entry, query, audioSnapshot))
                return true;
        }
    }
    return false;
}

bool DrawPropertyFilter(const char* id, std::string& search, ImGuiStorage& filteredStorage)
{
    ImGui::SetNextItemWidth(-1.0f);
    const bool changed = ImGui::InputTextWithHint(id, u8"筛选属性…", &search,
        ImGuiInputTextFlags_EscapeClearsAll);
    if (changed)
        filteredStorage.Clear();
    return changed;
}

const std::vector<const char*> AudioBusNames{"SFX", "Music", "UI", "Ambient", "Voice", "Master"};

bool DrawAudioBusName(std::string& name)
{
    const auto& style = ImGui::GetStyle();
    ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - style.ItemInnerSpacing.x);
    bool edited = ImGui::InputText("##value", &name);
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    if (ImGui::BeginCombo("##busChoices", nullptr, ImGuiComboFlags_NoPreview | ImGuiComboFlags_PopupAlignLeft))
    {
        for (const char* bus : AudioBusNames)
        {
            if (ImGui::Selectable(bus, name == bus) && name != bus)
            {
                name = bus;
                edited = true;
            }
        }
        ImGui::EndCombo();
    }
    return edited;
}

using RenderPassValue = Vans::VansSerializedValue;

const std::vector<const char*>* RenderPassEnumOptions(
    const std::string& field, const std::string& parent)
{
    static const std::vector<const char*> source{"scene", "projectInstances"};
    static const std::vector<const char*> history{"none", "previousFrame"};
    static const std::vector<const char*> size{"absolute", "renderResolution"};
    static const std::vector<const char*> colorFormat{
        "r8_unorm", "rgba8_unorm", "rgba16_sfloat", "rgba32_sfloat"};
    static const std::vector<const char*> lifetime{"frameLocal", "persistent"};
    static const std::vector<const char*> load{"clear", "load", "copyPrevious"};
    static const std::vector<const char*> bufferRole{"uniformInput", "storageInput"};
    if (parent.empty() && field == "history") return &history;
    if (parent == "source" && field == "kind") return &source;
    if (parent == "sharedSize" && field == "mode") return &size;
    if (parent == "color" && field == "format") return &colorFormat;
    if (parent == "color" || parent == "depth")
    {
        if (field == "lifetime") return &lifetime;
        if (field == "load") return &load;
    }
    if (field == "role") return &bufferRole;
    return nullptr;
}

const std::vector<const char*>* EnumOptions(const std::string& key,
    const std::string& authoringType, const std::string& parentKey)
{
    if (authoringType == "RenderPass")
        return RenderPassEnumOptions(key, parentKey);
    static const std::vector<const char*> bodyType{ "static", "dynamic", "kinematic" };
    static const std::vector<const char*> colliderType{ "box", "sphere", "capsule", "mesh", "convex" };
    static const std::vector<const char*> renderType{ "opaque", "transparent", "decal" };
    static const std::vector<const char*> rayTracingMode{ "auto", "enabled", "disabled" };
    static const std::vector<const char*> colorSpace{ "sRGB", "linear" };
    static const std::vector<const char*> playMode{ "static", "streaming" };
    static const std::vector<const char*> attenuationMode{ "linear", "inverse", "exponential" };
    static const std::vector<const char*> audioControlKind{
        "AudioReverbPreset", "AudioBusSnapshot", "AudioDuckingRules"
    };
    static const std::vector<const char*> reverbPreset{
        "generic", "room", "hall", "cave", "underwater"
    };
    static const std::vector<const char*> audioOcclusionMaterial{
        "custom", "thin", "wood", "stone", "metal", "glass", "fabric"
    };
    static const std::vector<const char*> normals{ "ifMissing", "always", "never" };
    static const std::vector<const char*> axis{ "auto", "x", "y", "z", "-x", "-y", "-z" };
    static const std::vector<const char*> collision{ "none", "mesh", "convex" };
    static const std::vector<const char*> climbing{ "easy", "constrained" };
    static const std::vector<const char*> driveMode{ "animation", "physics", "blend" };
	static const std::vector<const char*> actionGrantPersistence{
		"Transient", "OwnerLifetime", "Persistent"
	};
    static const std::vector<const char*> uiInputModes{"PassThrough", "ConsumeIfHit", "Exclusive", "Modal"};
    if (authoringType == "UIScreen" && parentKey == "inputPolicy" &&
        (key == "mouse" || key == "keyboard" || key == "gamepad" || key == "touch"))
        return &uiInputModes;

    const std::string field = Lower(key);
    if (field == "bodytype") return &bodyType;
    if (field == "collidertype") return &colliderType;
    if (field == "rendertype") return &renderType;
    if (field == "raytracingmode") return &rayTracingMode;
    if (field == "colorspace") return &colorSpace;
    if (field == "playmode") return &playMode;
    if (field == "attenuationmode") return &attenuationMode;
    if (field == "bus" || field == "triggerbus" || field == "targetbus")
        return &AudioBusNames;
    if (field == "assetkind") return &audioControlKind;
    if (field == "preset") return &reverbPreset;
    if (field == "occlusionmaterial") return &audioOcclusionMaterial;
    if (field == "generatenormals") return &normals;
    if (field == "sourceupaxis") return &axis;
    if (field == "collision") return &collision;
    if (field == "climbingmode") return &climbing;
    if (field == "drive_mode") return &driveMode;
	if (field == "persistence") return &actionGrantPersistence;
    return nullptr;
}

const std::vector<const char*>* LocalVolumetricFogEnumOptions(
	const std::string& key,
	const std::string& componentType,
	const std::string& pointer)
{
	if (Lower(componentType) != "localvolumetricfog")
		return nullptr;
	static const std::vector<const char*> projection{ "localXZ" };
	static const std::vector<const char*> addressMode{
		"clampToBorderZero", "clampToEdge", "repeat"
	};
	static const std::vector<const char*> scalarChannels{ "r", "g", "b", "a" };
	static const std::vector<const char*> vectorChannels{
		"rg", "rb", "ra", "gr", "gb", "ga",
		"br", "bg", "ba", "ar", "ag", "ab"
	};
	const std::string field = Lower(key);
	if (field == "projection") return &projection;
	if (field == "addressmode") return &addressMode;
	if (field == "channels")
		return Lower(pointer).find("/flow/") != std::string::npos
			? &vectorChannels : &scalarChannels;
	return nullptr;
}

const std::vector<const char*>* AudioReverbZoneShapeOptions(
    const std::string& label,
    const std::string& componentType)
{
    static const std::vector<const char*> reverbZoneShape{ "sphere", "box" };
    static const std::vector<const char*> reverbZonePreset{
        "generic", "room", "hall", "cave", "underwater"
    };
    const std::string loweredComponent = Lower(componentType);
    if ((loweredComponent == "audioreverbzone" || loweredComponent == "audiovolume") &&
        Lower(label) == "shape")
        return &reverbZoneShape;
    if ((loweredComponent == "audioreverbzone" || loweredComponent == "audiovolume") &&
        Lower(label) == "preset")
        return &reverbZonePreset;
    return nullptr;
}

Vans::VansSerializedValue MakeSerializedComponent(const std::string& type)
{
    return Vans::VansSerializedValue::Object({
        { "id", Vans::VansSerializedValue::String(Vans::VansComponentGuid::New().ToString()) },
        { "type", Vans::VansSerializedValue::String(type) },
        { "version", Vans::VansSerializedValue::Int(1) },
        { "enabled", Vans::VansSerializedValue::Bool(true) },
        { "data", Vans::VansComponentTypeCatalog::CreateDefaultData(type) }
    });
}

std::optional<Vans::VansSerializedValue> DefaultSerializedArrayElement(
    const std::string& label,
    const std::string& pointer,
    const std::string& componentType,
    const Vans::EditorAPI::ParticleAuthoringSchemaSnapshot& particleSchema)
{
    using Value = Vans::VansSerializedValue;
	if (componentType == "Animation" && label == "localAnimators")
		return Vans::VansComponentTypeCatalog::CreateLocalAnimatorBinding();
    if (componentType == "UIScreen" || componentType == "UIComponent")
    {
        const bool screen = componentType == "UIScreen";
        const auto empty = Value::String({});
        if (pointer == "/asset/events")
        {
            auto event = Value::Object({{"source", empty}, {"action", empty}, {"params", Value::Object({})}});
            Vans::SetSerializedObjectField(event, screen ? "event" : "name", Value::String("Click"));
            if (!screen)
                Vans::SetSerializedObjectField(event, "actionParam", empty);
            return event;
        }
        if (pointer == "/asset/states")
            return screen ? Value::Object({{"name", empty}, {"default", empty}, {"values", Value::Array({})}})
                : Value::Object({{"name", empty}, {"default", Value::Bool(false)}});
        if (!screen && pointer == "/asset/publicProperties")
            return Value::Object({{"name", empty}, {"type", Value::String("String")},
                {"binding", empty}, {"default", Value::String({})}});
        if (screen && pointer == "/asset/dependencies")
            return empty;
        if (screen && label == "values" && pointer.rfind("/asset/states/", 0) == 0)
            return empty;
    }
    if (componentType == "RetargetProfile")
    {
        const auto empty = Value::String({});
        if (pointer == "/asset/limbMappings")
            return Value::Object({
                {"id", empty},
                {"sourceBones", Value::Array({empty, empty, empty})},
                {"targetChain", empty}, {"positionWeight", Value::Float(1.0)}
            });
        if (pointer == "/asset/boneMappings")
            return Value::Object({
                {"sourceBone", empty}, {"targetBone", empty}, {"rotationReferenceBone", empty},
                {"rotationBlend", Value::Float(1.0)}, {"copyTranslationDelta", Value::Bool(false)}
            });
        if (pointer == "/asset/controlBones")
            return Value::Object({{"bone", empty}, {"referenceBone", empty}});
    }
    const std::string field = Lower(label);
    const std::string path = Lower(pointer);
    if (componentType == "Particle" && path.rfind("/asset/", 0) == 0)
    {
        if (label == "emitters")
            if (const auto* item = Vans::FindObjectField(particleSchema.defaults, "emitter")) return *item;
        if (const auto* items = Vans::FindObjectField(particleSchema.defaults, "arrayElements"))
            if (const auto* item = Vans::FindObjectField(*items, label)) return *item;
    }
	if (Lower(componentType) == "actionhost")
		if (auto item = Vans::VansGameplayActionHostAuthoring::CreateDefaultArrayElement(label))
			return item;
    if (componentType == "Cloth")
    {
        if (field == "influences") return Value::Object({{"boneGuid",Value::String("")},{"weight",Value::Float(1)}});
        if (field == "spheres") return Value::Object({{"id",Value::String(Vans::VansComponentGuid::New().ToString())},
            {"entityGuid",Value::String("")},{"radius",Value::Float(0.1)}});
        if (field == "capsules") return Value::Object({{"sphereA",Value::String("")},{"sphereB",Value::String("")}});
        if (field != "weldgroups" && path.find("/weldgroups/") != std::string::npos) return Value::Int(0);
    }
    if (componentType == "AudioDuckingRules" && pointer == "/asset/rules")
        return VansEngine::VansAudioMixValueCodec::EncodeDuckingRule({});
    if (componentType == "AudioBusSnapshot" && pointer == "/asset/buses")
        return Value::Object({{"bus", Value::String({})},
            {"gain", Value::Float(VansEngine::AudioBusSnapshotEntry{}.gain)}});
    return std::nullopt;
}

std::string_view ProfileComponentType(Vans::VansAssetType assetType)
{
    switch (assetType)
    {
    case Vans::VansAssetType::RetargetProfile: return "RetargetProfile";
    case Vans::VansAssetType::RagdollProfile: return "RagdollProfile";
    case Vans::VansAssetType::SkinProfile: return "SkinProfile";
    default: return {};
    }
}

const std::vector<const char*>* ProfileEnumOptions(
    const std::string& componentType, const std::string& parent, const std::string& field)
{
    if (componentType == "RetargetProfile")
    {
        static const std::vector<const char*> rootAlignment{"none", "feetToOwner"};
        static const std::vector<const char*> modelAlignment{"none", "sourceBindPose", "targetBindPose"};
        if (field == "rootAlignment") return &rootAlignment;
        if (field == "targetModelSpaceAlignment") return &modelAlignment;
    }
    if (componentType == "RagdollProfile")
    {
        static const std::vector<const char*> jointMotion{"locked", "limited", "free"};
        static const std::vector<const char*> driveMode{"slerp", "swing_twist"};
        if (parent == "linear_motion" || field == "swing_y_motion" || field == "swing_z_motion" ||
            field == "twist_motion") return &jointMotion;
        if (field == "angular_drive_mode") return &driveMode;
    }
    return nullptr;
}

bool DrawRetargetTranslationScale(Vans::VansSerializedValue& value, bool readOnly)
{
    using Value = Vans::VansSerializedValue;
    const auto current = Vans::ReadSerializedStringField(value, "mode");
    bool changed = false;
    BeginProperty("Mode");
    if (readOnly)
        ImGui::TextDisabled("%s", current.c_str());
    else if (ImGui::BeginCombo("##ScaleMode", current.c_str()))
    {
        for (const char* mode : {"autoPelvis", "compatibleSkeleton", "explicit"})
        {
            if (ImGui::Selectable(mode, current == mode) && current != mode)
            {
                value = Value::Object({{"mode", Value::String(mode)}});
                if (std::string_view(mode) == "explicit")
                    Vans::SetSerializedObjectField(value, "value", Value::Float(1.0));
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    if (Vans::ReadSerializedStringField(value, "mode") == "explicit")
    {
        auto* number = Vans::FindObjectField(value, "value");
        double scale = number ? Vans::ReadSerializedNumber(*number) : 1.0;
        BeginProperty("Scale");
        if (readOnly)
            ImGui::TextDisabled("%.4g", scale);
        else if (ImGui::InputDouble("##Scale", &scale, 0.0, 0.0, "%.7g"))
        {
            Vans::SetSerializedObjectField(value, "value", Value::Float(scale));
            changed = true;
        }
    }
    return changed;
}

const Vans::EditorAPI::NavigationAuthoringField* NavigationField(
    const Vans::EditorAPI::NavigationAuthoringSchema& schema,const std::string& component,const std::string& field,const std::string& mapId={})
{
    for(const auto& item:schema.fields)
        if(item.componentType==component && item.field==field && (item.mapId.empty() || item.mapId==mapId)) return &item;
    return nullptr;
}

bool IsAudioMetaRoot(const Vans::VansSerializedValue& metaRoot)
{
    return Vans::ReadSerializedStringField(metaRoot, "importer") == "AudioImporter";
}

bool EnsureSerializedField(
    Vans::VansSerializedValue& object,
    const std::string& name,
    Vans::VansSerializedValue defaultValue)
{
    if (object.kind != Vans::VansSerializedValue::Kind::Object)
        object = Vans::VansSerializedValue::Object({});
    if (Vans::FindObjectField(object, name))
        return false;
    Vans::SetSerializedObjectField(object, name, std::move(defaultValue));
    return true;
}

RenderPassValue DefaultRenderPassSize(const std::string& mode)
{
    using Value = RenderPassValue;
    if (mode == "renderResolution")
        return Value::Object({{"mode", Value::String(mode)}, {"scale", Value::Float(1)}});
    return Value::Object({{"mode", Value::String("absolute")},
        {"width", Value::Int(1024)}, {"height", Value::Int(1024)}});
}

RenderPassValue DefaultRenderPassTarget(bool depth, std::string name, const RenderPassValue& size)
{
    using Value = RenderPassValue;
    return Value::Object({{"name", Value::String(std::move(name))},
        {"format", Value::String(depth ? "d32_sfloat" : "rgba8_unorm")},
        {"size", size}, {"usage", Value::Array({Value::String(depth ? "depthAttachment" : "colorAttachment")})},
        {"lifetime", Value::String("frameLocal")}, {"load", Value::String("clear")},
        {"store", Value::String("store")},
        {"initialClear", Value::Array({Value::Float(depth ? 1.0 : 0.0),
            Value::Float(0), Value::Float(0), Value::Float(0)})}});
}

std::string NextRenderPassName(const RenderPassValue& items, const std::string& prefix)
{
    for (std::size_t number = 1;; ++number)
    {
        const auto name = prefix + std::to_string(number);
        if (std::none_of(items.arrayItems.begin(), items.arrayItems.end(), [&](const auto& entry)
            { return Vans::ReadSerializedStringField(entry, "name") == name; }))
            return name;
    }
}

RenderPassValue DefaultRenderPassBuffer(std::string name, bool instances, std::int64_t binding)
{
    using Value = RenderPassValue;
    return Value::Object({{"name", Value::String(std::move(name))},
        {"role", Value::String(instances ? "instanceInput" : "uniformInput")},
        {"layout", Value::String(instances ? "projectDrawInstance" : "custom")},
        {"binding", Value::Int(binding)}, {"stride", Value::Int(instances ? 96 : 16)},
        {"maxElements", Value::Int(instances ? 256 : 1)},
        {"update", Value::String("perFrame")}, {"lifetime", Value::String("frameLocal")}});
}

std::int64_t NextRenderPassBinding(const RenderPassValue& root)
{
    std::array<bool, Vans::VansProjectRenderPassDescriptorBindingLimit + 1> occupied{};
    occupied[0] = true;
    for (const char* collection : {"buffers", "textures"})
        if (const auto* array = Vans::FindObjectField(root, collection))
            for (const auto& entry : array->arrayItems)
            {
                const auto* binding = Vans::FindObjectField(entry, "binding");
                const auto index = binding ? binding->intValue : 1;
                if (index > 0 && index < static_cast<std::int64_t>(occupied.size()))
                    occupied[static_cast<std::size_t>(index)] = true;
            }
    return std::find(occupied.begin(), occupied.end(), false) - occupied.begin();
}

void AddRenderPassDisplayFields(RenderPassValue& root)
{
    using Value = RenderPassValue;
    const Vans::VansRenderPassAsset defaults;
    EnsureSerializedField(root, "enabled", Value::Bool(defaults.enabled));
    EnsureSerializedField(root, "history", Value::String("none"));
    EnsureSerializedField(root, "cameraWorldRect", Value::String({}));
    EnsureSerializedField(root, "buffers", Value::Array({}));
    EnsureSerializedField(root, "textures", Value::Array({}));
    EnsureSerializedField(root, "parameters", Value::Object({}));
    EnsureSerializedField(root, "budgetBytes", Value::Int(defaults.budgetBytes));
    EnsureSerializedField(root, "maxDraws", Value::Int(defaults.maxDraws));
    EnsureSerializedField(root, "filter", Value::Object({}));
    auto& filter = *Vans::FindObjectField(root, "filter");
    EnsureSerializedField(filter, "renderableKinds", Value::Array({Value::String("mesh")}));
    EnsureSerializedField(filter, "layers", Value::Array({}));
    EnsureSerializedField(filter, "cameraVisibleOnly", Value::Bool(defaults.cameraVisibleOnly));

    if (auto* targets = Vans::FindObjectField(root, "targets"))
        EnsureSerializedField(*targets, "color", Value::Array({}));
    if (auto* buffers = Vans::FindObjectField(root, "buffers"))
        for (auto& buffer : buffers->arrayItems)
        {
            EnsureSerializedField(buffer, "binding", Value::Int(1));
            if (Vans::ReadSerializedStringField(buffer, "role") == "instanceInput")
                EnsureSerializedField(buffer, "stride", Value::Int(96));
        }
}

void ApplyRenderPassSourceEdit(RenderPassValue& root, RenderPassValue& source)
{
    using Value = RenderPassValue;
    if (Vans::ReadSerializedStringField(source, "kind") == "scene")
    {
        source = Value::Object({{"kind", Value::String("scene")}});
        if (auto* buffers = Vans::FindObjectField(root, "buffers"))
        {
            auto& entries = buffers->arrayItems;
            const auto first = std::remove_if(entries.begin(), entries.end(), [](const auto& entry) {
                return Vans::ReadSerializedStringField(entry, "role") == "instanceInput";
            });
            entries.erase(first, entries.end());
        }
        return;
    }

    const auto binding = NextRenderPassBinding(root);
    EnsureSerializedField(root, "buffers", Value::Array({}));
    auto& buffers = *Vans::FindObjectField(root, "buffers");
    EnsureSerializedField(source, "stream", Value::String(NextRenderPassName(buffers, "instances")));
    EnsureSerializedField(source, "mesh", Value::Object({}));
    EnsureSerializedField(source, "overflow", Value::String("rejectNew"));
    const auto stream = Vans::ReadSerializedStringField(source, "stream");
    const auto input = std::find_if(buffers.arrayItems.begin(), buffers.arrayItems.end(), [](const auto& entry) {
        return Vans::ReadSerializedStringField(entry, "role") == "instanceInput";
    });
    if (input == buffers.arrayItems.end())
        buffers.arrayItems.push_back(DefaultRenderPassBuffer(stream, true, binding));
    else
        Vans::SetSerializedObjectField(*input, "name", Value::String(stream));
}

bool DrawRenderPassUsage(RenderPassValue& usage, const std::string& attachment, bool readOnly)
{
    bool changed = false;
    ImGui::TextUnformatted("Usage");
    ImGui::BeginDisabled(true);
    bool required = true;
    ImGui::Checkbox(attachment.c_str(), &required);
    ImGui::EndDisabled();
    ImGui::BeginDisabled(readOnly);
    for (const char* flag : {"sampled", "transferSrc", "transferDst"})
    {
        const auto entry = std::find_if(usage.arrayItems.begin(), usage.arrayItems.end(),
            [&](const auto& item) { return item.stringValue == flag; });
        bool enabled = entry != usage.arrayItems.end();
        if (!ImGui::Checkbox(flag, &enabled))
            continue;
        if (enabled)
            usage.arrayItems.push_back(RenderPassValue::String(flag));
        else
            usage.arrayItems.erase(entry);
        changed = true;
    }
    ImGui::EndDisabled();
    return changed;
}

void MergeSerializedDefaults(Vans::VansSerializedValue& target, const Vans::VansSerializedValue& defaults)
{
    using Value = Vans::VansSerializedValue;
    if (target.kind != Value::Kind::Object || defaults.kind != Value::Kind::Object) return;
    for (const auto& [name, fallback] : defaults.objectFields)
    {
        if (auto* field = Vans::FindObjectField(target, name)) MergeSerializedDefaults(*field, fallback);
        else Vans::SetSerializedObjectField(target, name, fallback);
    }
}

void MergeAudioMixAuthoringDefaults(Vans::VansSerializedValue& root, std::string_view type)
{
    using Value = Vans::VansSerializedValue;
    if (type == "AudioBusSnapshot")
    {
        EnsureSerializedField(root, "displayName", Value::String(Vans::VansAudioBusSnapshotAsset{}.displayName));
        EnsureSerializedField(root, "fadeSeconds", Value::Float(VansEngine::AudioBusSnapshot{}.fadeSeconds));
        EnsureSerializedField(root, "buses", Value::Array({}));
        for (auto& bus : Vans::FindObjectField(root, "buses")->arrayItems)
        {
            if (bus.kind != Value::Kind::Object)
                continue;
            EnsureSerializedField(bus, "bus", Value::String({}));
            EnsureSerializedField(bus, "gain", Value::Float(VansEngine::AudioBusSnapshotEntry{}.gain));
        }
    }
    else if (type == "AudioDuckingRules")
    {
        EnsureSerializedField(root, "displayName", Value::String(Vans::VansAudioDuckingRulesAsset{}.displayName));
        EnsureSerializedField(root, "rules", Value::Array({}));
        auto defaults = VansEngine::VansAudioMixValueCodec::EncodeDuckingRule({});
        Vans::SetSerializedObjectField(defaults, "triggerBus", Value::String({}));
        Vans::SetSerializedObjectField(defaults, "targetBus", Value::String({}));
        for (auto& rule : Vans::FindObjectField(root, "rules")->arrayItems)
            MergeSerializedDefaults(rule, defaults);
    }
}

bool DrawAudioSnapshotOverrides(Vans::VansSerializedValue& entry, bool readOnly, std::string_view query)
{
    using Value = Vans::VansSerializedValue;
    bool changed = false;
    for (const char* key : AudioSnapshotOverrideFields)
    {
        if (!MatchesPropertyLabel(key, query))
            continue;
        const auto* field = Vans::FindObjectField(entry, key);
        const bool lowpass = std::string_view(key) == "lowpassHighFrequencyGain";
        const bool valid = field && (lowpass
            ? (field->kind == Value::Kind::Int || field->kind == Value::Kind::Float)
            : field->kind == Value::Kind::Bool);
        const char* label = lowpass ? "Lowpass High Frequency Gain" : key[0] == 'm' ? "Muted" : "Soloed";
        ImGui::PushID(key);
        BeginProperty(label);
        ImGui::BeginDisabled(readOnly);
        if (lowpass)
        {
            bool overrideGain = field != nullptr;
            if (ImGui::Checkbox("Override", &overrideGain))
            {
                if (overrideGain)
                    Vans::SetSerializedObjectField(entry, key, Value::Float(1.0));
                else
                    Vans::EraseSerializedObjectField(entry, key);
                changed = true;
            }
            else if (overrideGain)
            {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(-1.0f);
                float gain = valid ? static_cast<float>(Vans::ReadSerializedNumber(*field)) : 1.0f;
                if (ImGui::DragFloat("##gain", &gain, 0.01f, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp))
                {
                    Vans::SetSerializedObjectField(entry, key, Value::Float(gain));
                    changed = true;
                }
            }
        }
        else
        {
            const char* options[]{"Inherit", "Off", "On"};
            int selection = !field ? 0 : valid ? (field->boolValue ? 2 : 1) : -1;
            if (ImGui::Combo("##value", &selection, options, IM_ARRAYSIZE(options)))
            {
                if (selection == 0)
                    Vans::EraseSerializedObjectField(entry, key);
                else
                    Vans::SetSerializedObjectField(entry, key, Value::Bool(selection == 2));
                changed = true;
            }
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    return changed;
}

// JSON 中 1 和 1.0 可以代表同一个浮点端口。按模块构造类型补齐显示快照，保留原始文档。
void MergeParticleFields(Vans::VansSerializedValue& target, const Vans::VansSerializedValue& defaults)
{
    using Value = Vans::VansSerializedValue;
    using Kind = Value::Kind;
    if (defaults.kind==Kind::Float && target.kind==Kind::Int)
        target=Value::Float(static_cast<double>(target.intValue));
    else if (defaults.kind==Kind::Object && target.kind==Kind::Object)
    {
        for (const auto& [name, fallback] : defaults.objectFields)
            if (auto* field=Vans::FindObjectField(target,name)) MergeParticleFields(*field,fallback);
            else Vans::SetSerializedObjectField(target,name,fallback);
    }
    else if (defaults.kind==Kind::Array && target.kind==Kind::Array &&
             defaults.arrayItems.size()==target.arrayItems.size())
        for (size_t i=0;i<target.arrayItems.size();++i)
            if (defaults.arrayItems[i].kind==Kind::Float) MergeParticleFields(target.arrayItems[i],defaults.arrayItems[i]);
}

// 只在作者主动同步时读 .vshader 目录。切换面板、播放和拖动节点均不触发 JSON 解析。
bool SyncParticleShaderInputs(Vans::EditorAPI::IAssetAuthoringEditorAPI& api,
    Vans::VansSerializedValue& shader, bool reset, std::string& error)
{
    using Value=Vans::VansSerializedValue;
    const auto schema=api.GetShaderAuthoringSchema(Vans::ReadSerializedStringField(shader,"forwardGuid"));
    if (!schema.available) { error=schema.message; return false; }
    if (!schema.definition || !schema.definition->FindProgram("ParticleForward") ||
        schema.definition->parameterWords > 16)
    {
        error=u8"粒子着色器需要 ParticleForward，参数不能超过四个 vec4。";
        return false;
    }
    auto fields=Value::Object({});
    const auto* old=Vans::FindObjectField(shader,"parameters");
    for (const auto& field : schema.definition->fields)
    {
        if (field.IsTexture()) continue;
        auto value = field.defaultValue;
        if (old && !reset)
            if (const auto* existing = Vans::FindObjectField(*old, field.key))
                if (field.Validate(*existing, error)) value = *existing;
        Vans::SetSerializedObjectField(fields,field.key,std::move(value));
    }
    error.clear();
    if (old && Vans::SerializedValuesEqual(*old,fields)) return false;
    Vans::SetSerializedObjectField(shader,"parameters",std::move(fields));
    return true;
}

void MergeParticleAuthoringSchema(Vans::VansSerializedValue& root,
    const Vans::EditorAPI::ParticleAuthoringSchemaSnapshot& schema)
{
    using Value = Vans::VansSerializedValue;
    if (const auto* asset = Vans::FindObjectField(schema.defaults, "asset")) MergeParticleFields(root, *asset);
    const auto* defaultEmitter = Vans::FindObjectField(schema.defaults, "emitter");
    const auto* modules = Vans::FindObjectField(schema.defaults, "modules");
    auto* emitters = Vans::FindObjectField(root, "emitters");
    if (!defaultEmitter || !modules || !emitters || emitters->kind != Value::Kind::Array) return;
    for (auto& emitter : emitters->arrayItems)
    {
        MergeParticleFields(emitter, *defaultEmitter);
        if (auto* outputs=Vans::FindObjectField(emitter,"outputs"))
            if (const auto* defaults=Vans::FindSerializedPointer(*defaultEmitter,"/outputs/0"))
                for (auto& output : outputs->arrayItems)
                    if (Vans::FindObjectField(output,"type")) MergeParticleFields(output,*defaults);
        for (const char* phase : {"initialize", "update"})
        {
            auto* stack = Vans::FindObjectField(emitter, phase);
            if (!stack || stack->kind != Value::Kind::Array) continue;
            for (auto& module : stack->arrayItems)
                for (const auto& entry : modules->arrayItems)
                    if (Vans::ReadSerializedStringField(entry, "phase") == phase)
                        if (const auto* definition = Vans::FindObjectField(entry, "definition"))
                            if (Vans::ReadSerializedStringField(*definition, "module") == Vans::ReadSerializedStringField(module, "module"))
                                MergeParticleFields(module, *definition);
        }
    }
}

void FillAudioImportDefaults(Vans::VansSerializedValue& settings)
{
    using Value = Vans::VansSerializedValue;
    EnsureSerializedField(settings, "playMode", Value::String("static"));
    EnsureSerializedField(settings, "loop", Value::Bool(false));
    EnsureSerializedField(settings, "autoPlay", Value::Bool(false));
    EnsureSerializedField(settings, "volume", Value::Float(1.0));
    EnsureSerializedField(settings, "pitch", Value::Float(1.0));
    EnsureSerializedField(settings, "spatial", Value::Bool(false));
    EnsureSerializedField(settings, "referenceDistance", Value::Float(1.0));
    EnsureSerializedField(settings, "maxDistance", Value::Float(100.0));
    EnsureSerializedField(settings, "rolloff", Value::Float(1.0));
    EnsureSerializedField(settings, "attenuationMode", Value::String("linear"));
    EnsureSerializedField(settings, "reverbSend", Value::Float(0.0));
    EnsureSerializedField(settings, "bus", Value::String("SFX"));
}

Vans::EditorAPI::AudioPreviewSettings BuildAudioPreviewSettings(const Vans::VansSerializedValue* settings)
{
    Vans::EditorAPI::AudioPreviewSettings preview;
    if (!settings || settings->kind != Vans::VansSerializedValue::Kind::Object)
        return preview;

    const std::string playMode = Vans::ReadSerializedStringField(*settings, "playMode", "streaming");
    preview.streaming = Lower(playMode) == "streaming";
    preview.loop = Vans::ReadSerializedBoolField(*settings, "loop", false);
    preview.volume = std::clamp(
        ReadSerializedFloatOr(Vans::FindObjectField(*settings, "volume"), preview.volume),
        0.0f,
        4.0f);
    preview.pitch = std::max(
        ReadSerializedFloatOr(Vans::FindObjectField(*settings, "pitch"), preview.pitch),
        0.01f);
    preview.spatial = Vans::ReadSerializedBoolField(*settings, "spatial", false);
    preview.referenceDistance = std::max(
        ReadSerializedFloatOr(Vans::FindObjectField(*settings, "referenceDistance"), preview.referenceDistance),
        0.01f);
    preview.maxDistance = std::max(
        ReadSerializedFloatOr(Vans::FindObjectField(*settings, "maxDistance"), preview.maxDistance),
        preview.referenceDistance + 0.01f);
    preview.rolloff = std::max(
        ReadSerializedFloatOr(Vans::FindObjectField(*settings, "rolloff"), preview.rolloff),
        0.0f);
    preview.attenuationMode = Vans::ReadSerializedStringField(*settings, "attenuationMode", preview.attenuationMode);
    if (preview.attenuationMode.empty())
        preview.attenuationMode = "linear";
    preview.reverbSend = std::clamp(
        ReadSerializedFloatOr(Vans::FindObjectField(*settings, "reverbSend"), preview.reverbSend),
        0.0f,
        1.0f);
    preview.bus = Vans::ReadSerializedStringField(*settings, "bus", preview.bus);
    if (preview.bus.empty())
        preview.bus = "Preview";
    return preview;
}

std::filesystem::path NormalizePreviewPath(std::filesystem::path path)
{
    if (!path.is_absolute())
        path = std::filesystem::absolute(path);
    return path.lexically_normal();
}

bool MergeLuaScriptFieldDefaults(
    Vans::VansSerializedValue& data,
    Vans::EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI,
    const std::vector<std::string>& scriptRoots,
    std::vector<Vans::LuaScriptFieldDescriptor>* descriptors)
{
    if (data.kind != Vans::VansSerializedValue::Kind::Object)
        data = Vans::VansSerializedValue::Object({});

    const std::string scriptPath = Vans::ReadSerializedStringField(data, "path");
    std::string entryName = Vans::ReadSerializedStringField(data, "entry");
    if (entryName.empty())
        entryName = Vans::ReadSerializedStringField(data, "class");
    if (scriptPath.empty())
        return false;

    Vans::VansSerializedValue* scriptFields = Vans::FindObjectField(data, "fields");
    if (!scriptFields || scriptFields->kind != Vans::VansSerializedValue::Kind::Object)
    {
        Vans::SetSerializedObjectField(data, "fields", Vans::VansSerializedValue::Object({}));
        scriptFields = Vans::FindObjectField(data, "fields");
    }

    struct LuaFieldSchemaCacheEntry
    {
        Vans::VansSerializedValue fields = Vans::VansSerializedValue::Object({});
        std::vector<Vans::LuaScriptFieldDescriptor> descriptors;
    };

    static std::unordered_map<std::string, LuaFieldSchemaCacheEntry> fieldDefaultsCache;
    static std::unordered_map<std::string, std::chrono::steady_clock::time_point>
        fieldDefaultsRetryAfter;
    static std::vector<std::string> cachedScriptRoots;
    if (cachedScriptRoots != scriptRoots)
    {
        cachedScriptRoots = scriptRoots;
        fieldDefaultsCache.clear();
        fieldDefaultsRetryAfter.clear();
    }
    const Vans::EditorAPI::ProjectBrowserRootSnapshot projectRoot =
		assetAuthoringAPI.GetProjectBrowserRoot();
    std::filesystem::path absoluteScriptPath(scriptPath);
    if (!absoluteScriptPath.is_absolute())
        absoluteScriptPath = std::filesystem::path(projectRoot.rootPath) / scriptPath;
    absoluteScriptPath = absoluteScriptPath.lexically_normal();

    std::error_code timeError;
    const auto lastWrite = std::filesystem::last_write_time(absoluteScriptPath, timeError);
    std::error_code sizeError;
    const auto fileSize = std::filesystem::file_size(absoluteScriptPath, sizeError);
    const std::string key = projectRoot.rootPath + "|" + scriptPath + "|" + entryName + "|" +
        absoluteScriptPath.generic_string() + "|" +
        (timeError ? std::string("missing") : std::to_string(lastWrite.time_since_epoch().count())) + "|" +
        (sizeError ? std::string("nosize") : std::to_string(fileSize));
    auto found = fieldDefaultsCache.find(key);
    if (found == fieldDefaultsCache.end())
    {
        const auto now = std::chrono::steady_clock::now();
        const auto retry = fieldDefaultsRetryAfter.find(key);
        if (retry != fieldDefaultsRetryAfter.end() && now < retry->second)
        {
            if (descriptors) descriptors->clear();
            return false;
        }
        const Vans::LuaScriptFieldDefaultsResult result =
            Vans::VansLuaScriptInspectorService::BuildDefaultFieldData(
                projectRoot.rootPath, scriptRoots, scriptPath, entryName);
        if (!result)
        {
            fieldDefaultsRetryAfter[key] = now + std::chrono::seconds(1);
            if (descriptors) descriptors->clear();
            if (!result.message.empty())
                VANS_LOG_WARN("[Inspector] Lua script field discovery failed: " << result.message);
            return false;
        }
        fieldDefaultsRetryAfter.erase(key);
        LuaFieldSchemaCacheEntry entry;
        entry.fields = Vans::VansSerializedValue::Object({});
        std::unordered_map<std::string, std::size_t> defaultIndices;
        defaultIndices.reserve(result.fields.size());
        for (const auto& [name, value] : result.fields)
            if (!name.empty() && !value.IsNull())
            {
                const auto [position, inserted] = defaultIndices.emplace(name, entry.fields.objectFields.size());
                if (inserted) entry.fields.objectFields.emplace_back(name, value);
                else entry.fields.objectFields[position->second].second = value;
            }
        entry.descriptors = result.descriptors;
        found = fieldDefaultsCache.emplace(key, std::move(entry)).first;
    }

    if (descriptors)
        *descriptors = found->second.descriptors;

    bool changed = false;
    if (!scriptFields || scriptFields->kind != Vans::VansSerializedValue::Kind::Object)
        return changed;

    std::unordered_set<std::string> present;
    present.reserve(scriptFields->objectFields.size() + found->second.fields.objectFields.size());
    for (const auto& [fieldName, fieldValue] : scriptFields->objectFields) present.insert(fieldName);
    for (const auto& [fieldName, fieldValue] : found->second.fields.objectFields)
    {
        if (present.insert(fieldName).second)
        {
            scriptFields->objectFields.emplace_back(fieldName, fieldValue);
            changed = true;
        }
    }
    return changed;
}

bool TryDrawSerializedLuaNumericField(
    const std::string& label,
    Vans::VansSerializedValue& value,
    const Vans::LuaScriptFieldDescriptor& descriptor,
    bool& changed)
{
    const bool hasNumericMetadata =
        descriptor.hasMinValue || descriptor.hasMaxValue || descriptor.hasSpeed;
    if (!hasNumericMetadata)
        return false;

    const float speed = static_cast<float>(descriptor.speed > 0.0 ? descriptor.speed : 0.05);
    ImGui::PushID(label.c_str());
    BeginProperty(label);

    if (descriptor.kind == Vans::LuaScriptInspectableFieldKind::Int)
    {
        std::int64_t edited = value.kind == Vans::VansSerializedValue::Kind::Int
            ? value.intValue
            : static_cast<std::int64_t>(Vans::ReadSerializedNumber(value));
        if (ImGui::DragScalar("##value", ImGuiDataType_S64, &edited, speed))
        {
            if (descriptor.hasMinValue)
                edited = (std::max)(edited, static_cast<std::int64_t>(descriptor.minValue));
            if (descriptor.hasMaxValue)
                edited = (std::min)(edited, static_cast<std::int64_t>(descriptor.maxValue));
            value = Vans::VansSerializedValue::Int(edited);
            changed = true;
        }
        ImGui::PopID();
        return true;
    }

    if (descriptor.kind == Vans::LuaScriptInspectableFieldKind::Float)
    {
        float edited = static_cast<float>(Vans::ReadSerializedNumber(value));
        const bool bounded = descriptor.hasMinValue && descriptor.hasMaxValue &&
            descriptor.maxValue > descriptor.minValue;
        const float minValue = bounded ? static_cast<float>(descriptor.minValue) : 0.0f;
        const float maxValue = bounded ? static_cast<float>(descriptor.maxValue) : 0.0f;
        if (ImGui::DragFloat("##value", &edited, speed, minValue, maxValue, "%.3f"))
        {
            if (descriptor.hasMinValue)
                edited = (std::max)(edited, static_cast<float>(descriptor.minValue));
            if (descriptor.hasMaxValue)
                edited = (std::min)(edited, static_cast<float>(descriptor.maxValue));
            value = Vans::VansSerializedValue::Float(edited);
            changed = true;
        }
        ImGui::PopID();
        return true;
    }

    ImGui::PopID();
    return false;
}

const Vans::VansSerializedValue* ReadLocalFogObjectField(
	const Vans::VansSerializedValue& object,
	const char* name)
{
	const Vans::VansSerializedValue* value = Vans::FindObjectField(object, name);
	return value && value->kind == Vans::VansSerializedValue::Kind::Object
		? value : nullptr;
}

std::string ReadLocalFogFieldAssetGuid(const Vans::VansSerializedValue& field)
{
	const Vans::VansSerializedValue* source = ReadLocalFogObjectField(field, "source");
	const Vans::VansSerializedValue* asset = source
		? Vans::FindObjectField(*source, "asset") : nullptr;
	if (!asset)
		return {};
	return asset->kind == Vans::VansSerializedValue::Kind::String
		? asset->stringValue
		: Vans::ReadSerializedStringField(*asset, "guid");
}

void DrawLocalFogDiagnostic(const ImVec4& color, const char* field, const char* message)
{
	ImGui::TextColored(color, "%s", field);
	ImGui::SameLine();
	ImGui::TextWrapped("%s", message);
}

void DrawLocalFogFieldPreview(
	const char* label,
	const Vans::EditorAPI::LocalFogFieldPreviewSnapshot& preview,
	Vans::EditorAPI::LocalFogFieldPreviewKind kind)
{
	if (!preview.available || preview.sampleColumns == 0 || preview.sampleRows == 0)
		return;
	const std::size_t expectedSamples =
		static_cast<std::size_t>(preview.sampleColumns) * preview.sampleRows;
	const bool isFlow = kind == Vans::EditorAPI::LocalFogFieldPreviewKind::FlowVector;
	if ((isFlow && preview.flowSamples.size() != expectedSamples) ||
		(!isFlow && preview.scalarSamples.size() != expectedSamples))
	{
		return;
	}

	ImGui::PushID(label);
	ImGui::TextDisabled("%s · selected channel preview", label);
	const float availableWidth = ImGui::GetContentRegionAvail().x;
	const float previewExtent = (std::max)(1.0f, (std::min)(220.0f, availableWidth));
	const ImVec2 size(previewExtent, previewExtent);
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	ImGui::InvisibleButton("##LocalFogFieldPreview", size);
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	const float cellWidth = size.x / static_cast<float>(preview.sampleColumns);
	const float cellHeight = size.y / static_cast<float>(preview.sampleRows);
	for (std::uint32_t y = 0; y < preview.sampleRows; ++y)
	{
		for (std::uint32_t x = 0; x < preview.sampleColumns; ++x)
		{
			const std::size_t index =
				static_cast<std::size_t>(y) * preview.sampleColumns + x;
			ImVec4 color;
			if (isFlow)
			{
				const Vans::EditorAPI::Vec2 flow = preview.flowSamples[index];
				color = ImVec4(
					std::clamp(flow.x * 0.5f + 0.5f, 0.0f, 1.0f),
					std::clamp(flow.y * 0.5f + 0.5f, 0.0f, 1.0f),
					0.5f,
					1.0f);
			}
			else
			{
				const float value = std::clamp(
					preview.scalarSamples[index], 0.0f, 1.0f);
				color = ImVec4(value, value, value, 1.0f);
			}
			const ImVec2 minimum(
				origin.x + static_cast<float>(x) * cellWidth,
				origin.y + static_cast<float>(y) * cellHeight);
			const ImVec2 maximum(minimum.x + cellWidth + 0.5f,
				minimum.y + cellHeight + 0.5f);
			drawList->AddRectFilled(minimum, maximum,
				ImGui::ColorConvertFloat4ToU32(color));
		}
	}

	if (isFlow)
	{
		const std::uint32_t arrowStride = (std::max)(
			1u, (std::max)(preview.sampleColumns, preview.sampleRows) / 8u);
		for (std::uint32_t y = arrowStride / 2u; y < preview.sampleRows; y += arrowStride)
		{
			for (std::uint32_t x = arrowStride / 2u; x < preview.sampleColumns; x += arrowStride)
			{
				const Vans::EditorAPI::Vec2 flow = preview.flowSamples[
					static_cast<std::size_t>(y) * preview.sampleColumns + x];
				const float magnitude = std::sqrt(flow.x * flow.x + flow.y * flow.y);
				if (magnitude <= 0.02f)
					continue;
				const float scale = (std::min)(cellWidth, cellHeight) *
					0.42f * static_cast<float>(arrowStride);
				const ImVec2 center(
					origin.x + (static_cast<float>(x) + 0.5f) * cellWidth,
					origin.y + (static_cast<float>(y) + 0.5f) * cellHeight);
				const ImVec2 tip(center.x + flow.x * scale,
					center.y + flow.y * scale);
				const float directionX = flow.x / magnitude;
				const float directionY = flow.y / magnitude;
				const float head = (std::min)(4.0f, scale * 0.35f);
				const ImVec2 left(
					tip.x - directionX * head - directionY * head * 0.55f,
					tip.y - directionY * head + directionX * head * 0.55f);
				const ImVec2 right(
					tip.x - directionX * head + directionY * head * 0.55f,
					tip.y - directionY * head - directionX * head * 0.55f);
				const ImU32 arrowColor = IM_COL32(255, 255, 255, 215);
				drawList->AddLine(center, tip, arrowColor, 1.2f);
				drawList->AddTriangleFilled(tip, left, right, arrowColor);
			}
		}
	}
	drawList->AddRect(origin, ImVec2(origin.x + size.x, origin.y + size.y),
		IM_COL32(150, 158, 170, 190));
	if (ImGui::IsItemHovered())
	{
		ImGui::SetTooltip("Source %u x %u%s", preview.sourceWidth,
			preview.sourceHeight,
			isFlow ? " · right = +X, down = +Z" : "");
	}
	ImGui::PopID();
}

struct LocalFogFieldValidation final
{
	bool samples = false;
	std::string assetGuid;
	std::string channels;
};

void DrawLocalVolumetricFogDiagnostics(
	Vans::EditorAPI::IAssetEditorAPI& assetAPI,
	Vans::EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI,
	const Vans::VansSerializedValue& data)
{
	const ImVec4 errorColor(0.95f, 0.30f, 0.28f, 1.0f);
	const ImVec4 warningColor(0.95f, 0.68f, 0.22f, 1.0f);
	const Vans::VansSerializedValue* shape = ReadLocalFogObjectField(data, "shapeMask");
	const Vans::VansSerializedValue* detail = ReadLocalFogObjectField(data, "detailNoise");
	const Vans::VansSerializedValue* flow = ReadLocalFogObjectField(data, "flow");

	int configuredTextureFetches = 0;
	const auto validateField = [&](const char* label,
		const Vans::VansSerializedValue* field,
		const char* defaultChannels,
		bool textureOptional,
		Vans::EditorAPI::LocalFogFieldPreviewKind previewKind)
	{
		LocalFogFieldValidation validation;
		if (!field || !Vans::ReadSerializedBoolField(*field, "enabled", false))
			return validation;
		const std::string assetGuid = ReadLocalFogFieldAssetGuid(*field);
		if (assetGuid.empty())
		{
			if (!textureOptional)
				DrawLocalFogDiagnostic(errorColor, label, "is enabled but has no Texture asset");
			return validation;
		}
		const Vans::EditorAPI::AssetGuidResolution resolved = assetAPI.ResolveAssetGuid(assetGuid);
		if (!resolved.found || resolved.asset.type != Vans::EditorAPI::AssetType::Texture)
		{
			DrawLocalFogDiagnostic(errorColor, label, "does not resolve to a Texture asset");
			return validation;
		}
		validation.samples = true;
		validation.assetGuid = assetGuid;
		if (!resolved.textureImport.available)
		{
			DrawLocalFogDiagnostic(warningColor, label, "Texture import metadata is unavailable");
			return validation;
		}
		const Vans::VansSerializedValue* source = ReadLocalFogObjectField(*field, "source");
		const std::string channels = source
			? Vans::ReadSerializedStringField(*source, "channels", defaultChannels)
			: defaultChannels;
		validation.channels = channels;
		Vans::VansLocalFogTextureChannel channel0{};
		Vans::VansLocalFogTextureChannel channel1{};
		const bool channelSelectionValid =
			previewKind == Vans::EditorAPI::LocalFogFieldPreviewKind::FlowVector
			? Vans::TryParseLocalFogVector2TextureChannels(
				channels, channel0, channel1)
			: Vans::TryParseLocalFogScalarTextureChannels(channels, channel0);
		if (!channelSelectionValid)
		{
			DrawLocalFogDiagnostic(errorColor, label,
				previewKind == Vans::EditorAPI::LocalFogFieldPreviewKind::FlowVector
				? "must select two distinct RGBA channels"
				: "must select one RGBA channel");
			return validation;
		}
		const Vans::VansLocalFogFieldTextureImportSettings importSettings{
			resolved.textureImport.linear,
			resolved.textureImport.compressed,
			resolved.textureImport.mipmapped,
			resolved.textureImport.channelCount,
			resolved.textureImport.precision
		};
		if (!Vans::ValidateLocalFogFieldTextureImportSettings(
			importSettings, Vans::RequiredLocalFogFieldChannelCount(channels)))
		{
			DrawLocalFogDiagnostic(errorColor, label,
				"Texture must be Linear, low8, uncompressed, mipmapped, and contain every selected channel");
			return validation;
		}
		Vans::EditorAPI::LocalFogFieldPreviewRequest previewRequest;
		previewRequest.assetGuid = validation.assetGuid;
		previewRequest.channels = validation.channels;
		previewRequest.kind = previewKind;
		const Vans::EditorAPI::LocalFogFieldPreviewSnapshot preview =
			assetAuthoringAPI.GetLocalFogFieldPreview(previewRequest);
		if (preview.available)
		{
			DrawLocalFogFieldPreview(label, preview, previewKind);
		}
		else if (!preview.message.empty())
		{
			DrawLocalFogDiagnostic(warningColor, label, preview.message.c_str());
		}
		return validation;
	};

	const LocalFogFieldValidation shapeValidation = validateField(
		"Shape Mask", shape, "r", false,
		Vans::EditorAPI::LocalFogFieldPreviewKind::Scalar);
	const LocalFogFieldValidation detailValidation = validateField(
		"Detail Noise", detail, "r", false,
		Vans::EditorAPI::LocalFogFieldPreviewKind::Scalar);
	const LocalFogFieldValidation flowValidation = validateField(
		"Flow Map", flow, "rg", true,
		Vans::EditorAPI::LocalFogFieldPreviewKind::FlowVector);
	const bool shapeSamples = shapeValidation.samples;
	const bool detailSamples = detailValidation.samples;
	const bool flowTextureSamples = flowValidation.samples;
	configuredTextureFetches += shapeSamples ? 1 : 0;

	const bool detailEnabled = detail &&
		Vans::ReadSerializedBoolField(*detail, "enabled", false) &&
		ReadSerializedFloatOr(Vans::FindObjectField(*detail, "influence"), 1.0f) > 1.0e-6f;
	const bool flowEnabled = flow && Vans::ReadSerializedBoolField(*flow, "enabled", false);
	const float flowSpeed = flow
		? ReadSerializedFloatOr(Vans::FindObjectField(*flow, "speedMetersPerSecond"), 0.0f)
		: 0.0f;
	const bool flowingDetail = detailEnabled && detailSamples && flowEnabled && flowSpeed > 1.0e-6f;
	const bool mappedFlowingDetail = flowingDetail && flowTextureSamples;
	configuredTextureFetches += detailSamples ? (mappedFlowingDetail ? 2 : 1) : 0;
	configuredTextureFetches += mappedFlowingDetail ? 1 : 0;

	if (flowEnabled && !detailEnabled)
		DrawLocalFogDiagnostic(warningColor, "Flow", "only advects enabled Detail Noise with non-zero influence");
	if (flowingDetail && detail)
	{
		const Vans::VansSerializedValue* mapping = ReadLocalFogObjectField(*detail, "mapping");
		if (mapping && Vans::ReadSerializedStringField(*mapping, "addressMode", "repeat") != "repeat")
			DrawLocalFogDiagnostic(errorColor, "Detail Noise", "must use Repeat while Flow is active");
	}
	if (shapeSamples || detailSamples)
		ImGui::TextWrapped("2D fields use Local XZ and are extruded along Local Y.");
	ImGui::TextWrapped("Configured upper bound: %d field texture fetches per volume/froxel hit.", configuredTextureFetches);
}

}

struct VansInspectorWindow::Impl
{
    explicit Impl(VansEditorSceneDocumentSession& sceneDocuments) : m_SceneDocuments(sceneDocuments) {}
    VansEditorSceneDocumentSession& m_SceneDocuments;

    void ShowWindow(Vans::EditorAPI::IEngineEditorAPI& api);
    void DrawSceneEntity(Vans::EditorAPI::IEngineEditorAPI& api);
	void DrawSceneSubObject(Vans::EditorAPI::IEngineEditorAPI& api);
    void DrawSceneSettings();
    void DrawAsset(Vans::EditorAPI::IEngineEditorAPI& api);
    void DrawRigCompilation(Vans::EditorAPI::IAnimationEditorAPI& api);
    void DrawProfileValidation(Vans::EditorAPI::IAnimationEditorAPI& animation,
        Vans::VansAssetType type, const Vans::VansSerializedValue& root);
    void DrawAudioAssetPreview(const std::filesystem::path& sourcePath,
        const Vans::VansSerializedValue& settings);
    bool DrawSerializedValue(const std::string& label, Vans::VansSerializedValue& value,
        const std::string& pointer, bool readOnly = false,
        const std::string& componentType = {}, const std::string& parentKey = {},
        std::string_view query = {});
    bool DrawSerializedLuaScriptFields(Vans::VansSerializedValue& fields,
        const std::vector<Vans::LuaScriptFieldDescriptor>& descriptors,
        const std::string& pointer, std::string_view query);
    bool DrawComponent(Vans::EditorAPI::IEngineEditorAPI& api, Vans::VansSerializedValue& component,
        const std::string& pointer, std::string_view query, bool& displayed, bool& removeRequested);
    bool DrawClothData(Vans::EditorAPI::IClothEditorAPI& api,Vans::VansSerializedValue& data,
        const std::string& componentGuid,const std::string& pointer);
    bool DrawNavigationData(Vans::EditorAPI::INavigationEditorAPI& api,Vans::VansSerializedValue& data,
        const std::string& type,const std::string& id,const std::string& pointer);
    bool LoadAssetDocuments(const std::filesystem::path& sourcePath);
    bool SaveAssetDocuments(bool reloadSceneOnSuccess = true);

    std::filesystem::path m_AssetPath;
    int m_TextureSourceWidth = 0;
    int m_TextureSourceHeight = 0;
    std::shared_ptr<Vans::VansOpenAssetDocument> m_AssetDocuments;
    std::optional<std::pair<Vans::VansAssetDocumentStateId, Vans::EditorAPI::AnimationRigCompileResult>> m_RigCompilation;
    InspectorControls::UIResourceKeyDraft m_UIResourceKeyDraft;
    std::string m_RenderPassParameterName;
    std::optional<Vans::VansAssetDocumentStateId> m_SourceSaveErrorState;
    std::optional<std::pair<Vans::VansAssetDocumentStateId, std::vector<Vans::VansAssetDocumentDiagnostic>>> m_ProfileValidation;
    std::string m_ShaderDraft, m_ShaderDraftBase;
    std::string m_PendingShader, m_PendingMaterial;
    std::filesystem::path m_ShaderDraftPath;
    std::string m_Error;
    std::string m_PropertySearch;
    std::string m_AssetPropertySearch;
    std::string m_AddComponentSearch;
    const Vans::VansSceneDocument* m_EntityDocument = nullptr;
    std::string m_EntityGuid;
    std::string m_EntityEditError;
    Vans::SceneStateId m_EntityFeedbackState = 0;
    std::string m_LodBuildMessage;
    bool m_HasPreparedSceneEdit = false;
    std::string m_AssetReferenceSearch;
    ImGuiStorage m_FilteredPropertyStorage;
    ImGuiStorage m_FilteredAssetPropertyStorage;
    std::vector<std::string> m_CollisionLayerNames;
    std::unique_ptr<Vans::EditorAPI::IAudioPreviewSession> m_AudioPreview;
    Vans::EditorAPI::IEngineEditorAPI* m_ActiveAPI = nullptr;
    Vans::EditorAPI::ParticleAuthoringSchemaSnapshot m_ParticleSchema;
    ImGuiTextFilter m_ParticleModuleFilter;
    VansParticleGraphEditor m_ParticleGraph;
    bool m_RequestParticleGraph = false;
    Vans::EditorAPI::NavigationAuthoringSchema m_NavigationSchema;
    std::string m_NavigationActiveMap;
    struct NavigationDraft { Vans::VansSerializedValue original,edited; };
    std::map<std::string,NavigationDraft> m_NavigationDrafts;
    std::string m_NavigationDraftEntity;
    std::optional<Vans::ObjectReferenceAssignment> m_PendingObjectReferenceEdit;
    struct SceneEntityDraft
    {
        const Vans::VansSceneDocument* document = nullptr;
        Vans::SceneDocumentSnapshot origin;
        std::string entityGuid;
        Vans::VansSerializedValue value;
        ImGuiID activeItem = 0;
        bool textInput = false;
    };
    std::optional<SceneEntityDraft> m_SceneEntityDraft;
    struct ClothDraft
    {
        std::string entityGuid,componentGuid;
        Vans::VansSerializedValue original,edited;
        Vans::EditorAPI::ClothAuthoringMesh mesh;
        VansEngine::VansClothSimulationBakeSettings simulationBake;
        int vertex=0,seamA=0,seamB=0;
        std::string error;
    };
    std::optional<ClothDraft> m_ClothDraft;
};

VansInspectorWindow::VansInspectorWindow(Vans::EditorAPI::IAudioEditorAPI& audioAPI,
    VansEditorSceneDocumentSession& sceneDocuments)
    : m_Impl(std::make_unique<Impl>(sceneDocuments))
{
    m_Impl->m_AudioPreview = audioAPI.CreateAudioPreviewSession();
}

VansInspectorWindow::~VansInspectorWindow() = default;

void VansInspectorWindow::RequestParticleGraph()
{
    m_Impl->m_RequestParticleGraph = true;
}

bool VansInspectorWindow::HasPendingEntityDraft() const
{
    return m_Impl->m_SceneEntityDraft &&
        m_Impl->m_SceneEntityDraft->document == m_Impl->m_SceneDocuments.Document();
}

void VansInspectorWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& api)
{
    m_Impl->ShowWindow(api);
}

bool VansInspectorWindow::Impl::DrawSerializedLuaScriptFields(
    Vans::VansSerializedValue& fields,
    const std::vector<Vans::LuaScriptFieldDescriptor>& descriptors,
    const std::string& pointer, std::string_view query)
{
    if (fields.kind != Vans::VansSerializedValue::Kind::Object)
        fields = Vans::VansSerializedValue::Object({});

    bool changed = false;
    std::unordered_set<std::string> rendered;
    rendered.reserve(descriptors.size());
    // 索引只指向当前作者值的成员序号；补入缺省值时不保留会被 vector 扩容失效的地址。
    std::unordered_map<std::string, std::size_t> fieldIndices;
    fieldIndices.reserve(fields.objectFields.size() + descriptors.size());
    for (std::size_t index = 0; index < fields.objectFields.size(); ++index)
        fieldIndices.emplace(fields.objectFields[index].first, index);
    for (const Vans::LuaScriptFieldDescriptor& descriptor : descriptors)
    {
        if (descriptor.name.empty())
            continue;

        auto position = fieldIndices.find(descriptor.name);
        if (position == fieldIndices.end() && Vans::HasLuaScriptFieldDefault(descriptor))
        {
            const auto index = fields.objectFields.size();
            fields.objectFields.emplace_back(descriptor.name, descriptor.defaultValue);
            position = fieldIndices.emplace(descriptor.name, index).first;
        }
        if (position == fieldIndices.end())
            continue;
        Vans::VansSerializedValue* field = &fields.objectFields[position->second].second;
        rendered.insert(descriptor.name);
        if (!MatchesSerializedProperty(descriptor.name, *field, query))
            continue;

        // 缺省值与类型整理只用于本帧显示，真正的控件操作才构成编辑。
        Vans::NormalizeLuaScriptFieldValue(*field, descriptor);
        const std::string fieldPointer = pointer + "/" + EscapePointerToken(descriptor.name);
        Vans::ObjectReferenceSlotDescriptor objectReferenceSlot;
        if (Vans::VansEditorPropertyDescriptorRegistry::TryResolveLuaScriptFieldObjectReferenceSlot(
            descriptor,
            objectReferenceSlot))
        {
            if (objectReferenceSlot.expectedDomain == Vans::EditorObjectDomain::ProjectAsset)
            {
                changed |= DrawSerializedAssetReference(m_ActiveAPI,
                    descriptor.name,
                    *field,
                    fieldPointer,
                    objectReferenceSlot,
                    m_AssetReferenceSearch);
            }
            else
            {
                changed |= DrawSerializedEditorObjectReference(m_SceneDocuments.Document(), m_PendingObjectReferenceEdit,
                    descriptor.name,
                    *field,
                    fieldPointer,
                    &objectReferenceSlot);
            }
            continue;
        }
        if (!TryDrawSerializedLuaNumericField(descriptor.name, *field, descriptor, changed))
        {
            changed |= DrawSerializedValue(
                descriptor.name,
                *field,
                fieldPointer,
                false,
                "Script",
                "fields",
                query);
        }
    }

    for (auto& [fieldName, fieldValue] : fields.objectFields)
    {
        if (rendered.find(fieldName) != rendered.end())
            continue;
        changed |= DrawSerializedValue(
            fieldName,
            fieldValue,
            pointer + "/" + EscapePointerToken(fieldName),
            false,
            "Script",
            "fields",
            query);
    }
    return changed;
}

bool VansInspectorWindow::Impl::DrawNavigationData(Vans::EditorAPI::INavigationEditorAPI& api,
    Vans::VansSerializedValue& data,const std::string& type,const std::string& id,const std::string& pointer)
{
    auto [entry,inserted]=m_NavigationDrafts.try_emplace(id,NavigationDraft{data,data});
    auto& draft=entry->second;
    if(!inserted && !Vans::SerializedValuesEqual(draft.original,data)) draft={data,data};
    const auto pendingReference=m_PendingObjectReferenceEdit;
    const auto originalShape=Vans::ReadSerializedStringField(draft.edited,"shape");
    for(auto& [name,value]:draft.edited.objectFields)
    {
        m_NavigationActiveMap=Vans::ReadSerializedStringField(draft.edited,"mapId");
        DrawSerializedValue(name,value,pointer+"/data/"+EscapePointerToken(name),false,type,"data");
    }
    m_NavigationActiveMap.clear();
    // 草稿只修改值；整组 Apply 之前不得向场景作者事务发布引用赋值。
    m_PendingObjectReferenceEdit=pendingReference;
    const auto selectedShape=Vans::ReadSerializedStringField(draft.edited,"shape");
    if(originalShape!=selectedShape) if(const auto* field=NavigationField(m_NavigationSchema,type,"shape"))
    {
        const auto choice=std::find_if(field->choices.begin(),field->choices.end(),
            [&](const auto& item){return item.value.kind==Vans::VansSerializedValue::Kind::String && item.value.stringValue==selectedShape;});
        if(choice!=field->choices.end() && choice->componentFields.kind==Vans::VansSerializedValue::Kind::Object)
        {
            auto replacement=choice->componentFields;
            for(auto& [name,value]:replacement.objectFields) if(name!="shape")
                if(const auto* old=Vans::FindObjectField(draft.edited,name)) value=*old;
            auto& fields=draft.edited.objectFields;
            fields.erase(std::remove_if(fields.begin(),fields.end(),[&](const auto& member)
                {return std::find(field->replacedFields.begin(),field->replacedFields.end(),member.first)!=field->replacedFields.end();}),fields.end());
            for(auto& member:replacement.objectFields) fields.push_back(std::move(member));
        }
    }
    if(type=="NavigationModifier" && originalShape!="Convex" && Vans::ReadSerializedStringField(draft.edited,"shape")=="Convex")
    {
        auto* vertices=Vans::FindObjectField(draft.edited,"convexVerticesMeters");
        const auto* center=Vans::FindObjectField(draft.edited,"centerMeters");
        const auto* extent=Vans::FindObjectField(draft.edited,"halfExtentsMeters");
        if(vertices && vertices->arrayItems.empty() && center && extent && center->arrayItems.size()==3 && extent->arrayItems.size()==3)
        {
            const auto x=Vans::ReadSerializedNumber(center->arrayItems[0]),z=Vans::ReadSerializedNumber(center->arrayItems[2]);
            const auto ex=Vans::ReadSerializedNumber(extent->arrayItems[0]),ez=Vans::ReadSerializedNumber(extent->arrayItems[2]);
            using Value=Vans::VansSerializedValue;
            *vertices=Value::Array({Value::Array({Value::Float(x-ex),Value::Float(z-ez)}),Value::Array({Value::Float(x+ex),Value::Float(z-ez)}),
                Value::Array({Value::Float(x+ex),Value::Float(z+ez)}),Value::Array({Value::Float(x-ex),Value::Float(z+ez)})});
        }
    }
    if(type=="NavigationModifier" && originalShape!="Box" && Vans::ReadSerializedStringField(draft.edited,"shape")=="Box")
        Vans::SetSerializedObjectField(draft.edited,"convexVerticesMeters",Vans::VansSerializedValue::Array({}));
    const auto validation=api.ValidateNavigationComponent(type,draft.edited);
    if(!validation.valid) ImGui::TextWrapped("%s",validation.error.c_str());
    if((type=="NavigationSurface" || type=="NavigationObstacle" || type=="NavigationLink") && !m_NavigationSchema.runtimeDiagnostic.empty())
        ImGui::TextWrapped("%s",m_NavigationSchema.runtimeDiagnostic.c_str());
    if(type=="NavigationObstacle" && !m_NavigationSchema.obstacleCapabilities.empty()) ImGui::TextWrapped("%s",m_NavigationSchema.obstacleCapabilities.c_str());
    const bool dirty=!Vans::SerializedValuesEqual(data,draft.edited);
    bool applied=false;
    ImGui::BeginDisabled(!dirty || !validation.valid);
    if(ImGui::Button("Apply Component"))
    { data=draft.edited; draft.original=data; applied=true; }
    ImGui::EndDisabled();
    VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Revert Component").x + ImGui::GetStyle().FramePadding.x * 2);
    ImGui::BeginDisabled(!dirty);
    if(ImGui::Button("Revert Component")) draft={data,data};
    ImGui::EndDisabled();
    return applied;
}

bool VansInspectorWindow::Impl::DrawSerializedValue(
    const std::string& label,
    Vans::VansSerializedValue& value,
    const std::string& pointer,
    bool readOnly,
    const std::string& componentType,
    const std::string& parentKey,
    std::string_view query)
{
    const bool renderPass = componentType == "RenderPass";
    const bool terrainAsset = componentType == "Terrain";
    const bool particleAsset = componentType == "Particle" && pointer.rfind("/asset/emitters/", 0) == 0;
    const bool audioSnapshot = componentType == "AudioBusSnapshot";
    const bool snapshotBus = audioSnapshot && parentKey == "buses" &&
        value.kind == Vans::VansSerializedValue::Kind::Object;
    if (!MatchesSerializedProperty(label, value, query, audioSnapshot) &&
        !(snapshotBus && MatchesAudioSnapshotOverride(query)))
        return false;
    const bool filtering = !query.empty();
    if (MatchesPropertyLabel(label, query))
        query = {};
    if (componentType == "UIController" && (label == "preload" || label == "autoOpen"))
    {
        ImGui::BeginDisabled(readOnly);
        const bool edited = DrawUIAssetReferences(m_ActiveAPI, FriendlyLabel(label), value, pointer,
            Vans::EditorAPI::AssetType::UIScreen, m_AssetReferenceSearch);
        ImGui::EndDisabled();
        return edited && !readOnly;
    }
    const bool compactCollection = !filtering &&
        ((componentType == "AnimationRig" &&
            (label == "semanticBones" || label == "attachmentProfiles" || label == "chains" ||
             label == "contacts" || label == "goals" || label == "jointLimits" ||
             label == "rotationDistributions" || label == "sockets" || label == "virtualBones")) ||
         (componentType == "RetargetProfile" &&
            (label == "limbMappings" || label == "boneMappings" || label == "controlBones" ||
             parentKey == "limbMappings" || parentKey == "boneMappings" || parentKey == "controlBones")) ||
         (componentType == "RagdollProfile" &&
            (label == "bodies" || label == "joints" || label == "disabled_collision_pairs" ||
             label == "additional_shapes" || label == "convex_vertices" || parentKey == "bodies" ||
             parentKey == "joints" || parentKey == "disabled_collision_pairs")) ||
         (renderPass && (parentKey == "color" || parentKey == "buffers" || parentKey == "textures" ||
             parentKey == "parameters")) ||
         (componentType == "SkinProfile" && (label == "scattering" || label == "surface" ||
             label == "transmission")) ||
         (terrainAsset && (label == "layers" || parentKey == "layers")));

    ImGui::PushID(pointer.c_str());
    bool changed = false;
    if (terrainAsset && (pointer == "/asset/heightmap" || parentKey == "splatmaps" ||
        (pointer.rfind("/asset/layers/", 0) == 0 &&
         (label == "albedo" || label == "normal" || label == "roughness"))))
    {
        const auto slot = Vans::VansEditorPropertyDescriptorRegistry::ProjectAssetReferenceSlot(
            Vans::EditorAPI::AssetType::Texture, Vans::ObjectReferenceStoragePolicy::EditorObjectReference);
        ImGui::PopID();
        ImGui::BeginDisabled(readOnly);
        const bool edited = DrawSerializedAssetReference(m_ActiveAPI, label, value, pointer,
            slot, m_AssetReferenceSearch);
        ImGui::EndDisabled();
        if (edited && !readOnly)
            value = Vans::MakeSerializedProjectAssetObjectReference(
                Vans::ReadSerializedStringField(value, "guid"), "texture");
        return edited && !readOnly;
    }
    if (renderPass)
    {
        using AssetType = Vans::EditorAPI::AssetType;
        AssetType referenceType = AssetType::Unknown;
        if (parentKey == "shaders") referenceType = AssetType::Shader;
        if (pointer == "/asset/source/mesh") referenceType = AssetType::Model;
        if (label == "asset" && pointer.rfind("/asset/textures/", 0) == 0) referenceType = AssetType::Texture;
        if (referenceType != AssetType::Unknown)
        {
            ImGui::PopID();
            ImGui::BeginDisabled(readOnly);
            const bool edited = DrawSerializedAssetReference(m_ActiveAPI, label, value, pointer,
                Vans::VansEditorPropertyDescriptorRegistry::ProjectAssetReferenceSlot(referenceType),
                m_AssetReferenceSearch);
            ImGui::EndDisabled();
            return edited;
        }
        if (label == "usage" && (parentKey == "color" || parentKey == "depth"))
        {
            const bool edited = DrawRenderPassUsage(value,
                parentKey == "depth" ? "depthAttachment" : "colorAttachment", readOnly);
            ImGui::PopID();
            return edited;
        }
        readOnly |= pointer == "/asset/anchor" || pointer == "/asset/executor" ||
            pointer == "/asset/source/overflow" || pointer == "/asset/filter/renderableKinds" ||
            pointer == "/asset/targets/depth/format" ||
            ((parentKey == "color" || parentKey == "depth") && (label == "store" || label == "samples")) ||
            (pointer.rfind("/asset/buffers/", 0) == 0 && (label == "update" || label == "lifetime"));
    }
    if(componentType=="Cloth")
    {
        if(label=="simulationMesh")
        {
            const auto* triangles=Vans::FindObjectField(value,"triangles");
            ImGui::Text("Simulation mesh: %s",triangles?"baked surface mapping":"source mesh");
            if(triangles)ImGui::Text("Simulation triangles: %zu",triangles->arrayItems.size()/3);
            ImGui::PopID();return false;
        }
        const bool sourceEntity=pointer.find("/attachment/animationSource/entityGuid")!=std::string::npos;
        if(label=="geometryFingerprint" || pointer.find("/attachment/animationSource/componentGuid")!=std::string::npos)
            readOnly=true;
        if(!readOnly && m_ClothDraft && m_ActiveAPI && value.kind==Vans::VansSerializedValue::Kind::String &&
            (label=="entityGuid" || label=="boneGuid" || label=="sphereA" || label=="sphereB"))
        {
            BeginProperty(label);
            if(ImGui::BeginCombo("##value",value.stringValue.empty()?"Choose reference":value.stringValue.c_str()))
            {
                if(sourceEntity)
                {
                    auto& animationAPI=static_cast<Vans::EditorAPI::IAnimationEditorAPI&>(*m_ActiveAPI);
                    const auto skeletons=animationAPI.GetSceneSkeletonHierarchy({});
                    for(const auto& rig:skeletons.rigs)
                    {
                        const auto caption=rig.nodeName+"##"+rig.animationComponentGuid;
                        if(ImGui::Selectable(caption.c_str(),value.stringValue==rig.entityGuid))
                        {
                            value=Vans::VansSerializedValue::String(rig.entityGuid);
                            auto* attachment=Vans::FindObjectField(m_ClothDraft->edited,"attachment");
                            auto* source=attachment?Vans::FindObjectField(*attachment,"animationSource"):nullptr;
                            if(source)Vans::SetSerializedObjectField(*source,"componentGuid",Vans::VansSerializedValue::String(rig.animationComponentGuid));
                            changed=true;
                        }
                    }
                }
                else if(label=="entityGuid")
                {
                    if(auto* document=m_SceneDocuments.Document())
                    {
                        const auto snapshot=document->CreateSnapshot();
                        if(const auto* entities=Vans::FindObjectField(snapshot.Root(),"entities"))
                            for(const auto& entity:entities->arrayItems)
                            {
                                const auto guid=Vans::ReadSerializedStringField(entity,"id");
                                const auto caption=Vans::ReadSerializedStringField(entity,"name",guid)+"##"+guid;
                                if(ImGui::Selectable(caption.c_str(),value.stringValue==guid))
                                {value=Vans::VansSerializedValue::String(guid);changed=true;}
                            }
                    }
                }
                else if(label=="boneGuid")
                {
                    const auto* attachment=Vans::FindObjectField(m_ClothDraft->edited,"attachment");
                    const auto* source=attachment?Vans::FindObjectField(*attachment,"animationSource"):nullptr;
                    if(source && !source->IsNull())
                    {
                        auto& animationAPI=static_cast<Vans::EditorAPI::IAnimationEditorAPI&>(*m_ActiveAPI);
                        const auto skeletons=animationAPI.GetSceneSkeletonHierarchy(Vans::ReadSerializedStringField(*source,"entityGuid"));
                        for(const auto& rig:skeletons.rigs)
                            if(rig.animationComponentGuid==Vans::ReadSerializedStringField(*source,"componentGuid"))
                                for(const auto& bone:rig.bones)
                                {
                                    const auto caption=bone.name+" | "+bone.canonicalPath+"##"+bone.guid;
                                    if(ImGui::Selectable(caption.c_str(),value.stringValue==bone.guid))
                                    {value=Vans::VansSerializedValue::String(bone.guid);changed=true;}
                                }
                    }
                }
                else
                {
                    const auto* collision=Vans::FindObjectField(m_ClothDraft->edited,"collision");
                    const auto* spheres=collision?Vans::FindObjectField(*collision,"spheres"):nullptr;
                    if(spheres)for(const auto& sphere:spheres->arrayItems)
                    {
                        const auto id=Vans::ReadSerializedStringField(sphere,"id");
                        const auto caption=Vans::ReadSerializedStringField(sphere,"entityGuid")+"##"+id;
                        if(ImGui::Selectable(caption.c_str(),value.stringValue==id))
                        {value=Vans::VansSerializedValue::String(id);changed=true;}
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();return changed;
        }
    }
    if(parentKey=="data" && value.kind==Vans::VansSerializedValue::Kind::Object)
        if(const auto* field=NavigationField(m_NavigationSchema,componentType,label,m_NavigationActiveMap))
        {
            Vans::SerializedObjectReferenceValue reference;
            if(Vans::TryReadSerializedObjectReference(value,reference) && reference.domain=="SceneComponent")
            {
                BeginProperty(label);
                const auto current=std::find_if(field->choices.begin(),field->choices.end(),
                    [&](const auto& item){return Vans::SerializedValuesEqual(item.value,value);});
                const auto caption=current==field->choices.end()?"Select Collider":current->label.c_str();
                if(ImGui::BeginCombo("##value",caption))
                {
                    for(const auto& item:field->choices) if(ImGui::Selectable(item.label.c_str(),Vans::SerializedValuesEqual(item.value,value)))
                    { value=item.value; changed=true; }
                    ImGui::EndCombo();
                }
                ImGui::PopID(); return changed;
            }
        }
    Vans::EditorPropertyDescriptor propertyDescriptor = renderPass
        ? Vans::EditorPropertyDescriptor{}
        : Vans::VansEditorPropertyDescriptorRegistry::Resolve(componentType, parentKey, label);
    const bool particleShader=componentType=="Particle" && parentKey=="projectShader" &&
        (label=="forwardGuid" || label=="captureGuid" || label=="pathTracingGuid");
    const bool particleMesh=particleAsset && parentKey=="outputs" && label=="meshGuid";
    if (particleMesh || particleShader || (componentType == "Particle" && ParticleAssetIsTextureReference(m_ParticleSchema, pointer)))
    {
        propertyDescriptor.kind = Vans::EditorPropertyKind::ObjectReference;
        propertyDescriptor.source = Vans::EditorPropertyDescriptorSource::Declared;
        propertyDescriptor.objectReferenceSlot = Vans::VansEditorPropertyDescriptorRegistry::ProjectAssetReferenceSlot(
            particleMesh ? Vans::EditorAPI::AssetType::Model :
                particleShader ? Vans::EditorAPI::AssetType::Shader : Vans::EditorAPI::AssetType::Texture,
            Vans::ObjectReferenceStoragePolicy::GuidString);
    }
    const Vans::ObjectReferenceSlotDescriptor* objectReferenceSlot =
        propertyDescriptor.IsObjectReference() ? &propertyDescriptor.objectReferenceSlot : nullptr;
    const Vans::EditorAPI::AssetType assetType = objectReferenceSlot
        ? objectReferenceSlot->expectedAssetType
        : Vans::EditorAPI::AssetType::Unknown;
    const bool allowProjectAssetSlot =
        objectReferenceSlot &&
        objectReferenceSlot->expectedDomain == Vans::EditorObjectDomain::ProjectAsset &&
        assetType != Vans::EditorAPI::AssetType::Unknown &&
        propertyDescriptor.IsDeclared();
    if (objectReferenceSlot && objectReferenceSlot->expectedDomain == Vans::EditorObjectDomain::ProjectAsset &&
        assetType != Vans::EditorAPI::AssetType::Unknown)
    {
        // Normalize a display copy. Asset fields are persisted by an explicit
        // assignment, or as part of the domain's ordinary authoring transaction.
        auto reference = value;
        Vans::NormalizeObjectReferenceSlotValue(reference, *objectReferenceSlot);
        auto slot = *objectReferenceSlot;
        bool drawReference = false;
        if (reference.kind == Vans::VansSerializedValue::Kind::String)
        {
            drawReference = allowProjectAssetSlot || (!reference.stringValue.empty() && m_ActiveAPI &&
                static_cast<Vans::EditorAPI::IAssetEditorAPI&>(*m_ActiveAPI).ResolveAssetGuid(reference.stringValue).found);
            slot.storagePolicy = Vans::ObjectReferenceStoragePolicy::GuidString;
        }
        else if (reference.kind == Vans::VansSerializedValue::Kind::Object)
            drawReference = Vans::FindObjectField(reference, "guid") != nullptr;
        if (drawReference)
        {
            ImGui::PopID();
            ImGui::BeginDisabled(readOnly);
            const bool edited = DrawSerializedAssetReference(m_ActiveAPI, label, reference, pointer, slot, m_AssetReferenceSearch);
            ImGui::EndDisabled();
            if (edited && !readOnly)
                value = std::move(reference);
            return edited && !readOnly;
        }
    }
    if (value.kind == Vans::VansSerializedValue::Kind::Object &&
        Vans::FindObjectField(value, "domain") != nullptr)
    {
        ImGui::PopID();
        return DrawSerializedEditorObjectReference(m_SceneDocuments.Document(), m_PendingObjectReferenceEdit,
            label, value, pointer, objectReferenceSlot, readOnly);
    }
    const std::string loweredParentKey = Lower(parentKey);
    if (componentType == "Material" && value.kind == Vans::VansSerializedValue::Kind::Object &&
        loweredParentKey.find("parameters") != std::string::npos &&
        (Vans::FindObjectField(value, "value") || Vans::FindObjectField(value, "default")))
    {
        const bool edited = DrawSerializedMaterialParameter(label, value, readOnly);
        ImGui::PopID();
        return edited;
    }

    if (!readOnly && componentType == "UIComponent" && label == "default")
    {
        constexpr std::string_view propertiesPrefix = "/asset/publicProperties/";
        const std::string_view address = pointer;
        const auto field = address.find('/', propertiesPrefix.size());
        using Kind = Vans::VansSerializedValue::Kind;
        if (address.substr(0, propertiesPrefix.size()) == propertiesPrefix && field != std::string_view::npos &&
            address.substr(field) == "/default" && value.kind != Kind::Object && value.kind != Kind::Array)
        {
            const bool edited = InspectorControls::DrawUIComponentDefault(value);
            ImGui::PopID();
            return edited;
        }
    }

    switch (value.kind)
    {
    case Vans::VansSerializedValue::Kind::Object:
    {
        const ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth |
            (compactCollection ? 0 : ImGuiTreeNodeFlags_DefaultOpen);
        if (ImGui::TreeNodeEx("##Object", flags, "%s", FriendlyLabel(label).c_str()))
        {
            if (componentType=="Particle" && label=="projectShader" && m_ActiveAPI && !readOnly)
            {
                const bool sync=ImGui::SmallButton(u8"同步着色器参数");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"按前向着色器更新参数，保留同名同类型的值，移除旧参数。");
                ImGui::SameLine();
                const bool reset=ImGui::SmallButton(u8"恢复默认值");
                if (sync || reset) changed=SyncParticleShaderInputs(*m_ActiveAPI,value,reset,m_Error);
            }
            if (componentType == "RetargetProfile" && pointer == "/asset/translationScale")
            {
                changed = DrawRetargetTranslationScale(value, readOnly);
                ImGui::TreePop();
                break;
            }
			const std::string semanticParent = componentType == "Animation" && parentKey == "localAnimators"
				? parentKey : Vans::ReadSerializedStringField(value, "module", label);
            const bool passTargets = renderPass && pointer == "/asset/targets";
            const bool passParameters = renderPass && pointer == "/asset/parameters";
            const bool passColor = renderPass && pointer.rfind("/asset/targets/color/", 0) == 0 &&
                parentKey == "color";
            const bool passDepth = renderPass && pointer == "/asset/targets/depth";
            const bool instanceInput = renderPass && pointer.rfind("/asset/buffers/", 0) == 0 &&
                Vans::ReadSerializedStringField(value, "role") == "instanceInput";
            RenderPassValue sharedSize;
            if (passTargets)
            {
                const auto* colors = Vans::FindObjectField(value, "color");
                const auto* depth = Vans::FindObjectField(value, "depth");
                const auto* first = colors && !colors->arrayItems.empty() ? &colors->arrayItems.front() : depth;
                const auto* size = first ? Vans::FindObjectField(*first, "size") : nullptr;
                sharedSize = size ? *size : DefaultRenderPassSize("absolute");
                const auto mode = Vans::ReadSerializedStringField(sharedSize, "mode");
                if (mode == "renderResolution")
                    EnsureSerializedField(sharedSize, "scale", RenderPassValue::Float(1));
                if (DrawSerializedValue("sharedSize", sharedSize, pointer + "/sharedSize", readOnly,
                    componentType, label, query))
                {
                    const auto newMode = Vans::ReadSerializedStringField(sharedSize, "mode");
                    if (newMode != mode)
                        sharedSize = DefaultRenderPassSize(newMode);
                    if (auto* editableColors = Vans::FindObjectField(value, "color"))
                        for (auto& target : editableColors->arrayItems)
                            Vans::SetSerializedObjectField(target, "size", sharedSize);
                    if (auto* editableDepth = Vans::FindObjectField(value, "depth"))
                        Vans::SetSerializedObjectField(*editableDepth, "size", sharedSize);
                    changed = first != nullptr;
                }
            }
            const auto stage = particleAsset && parentKey == "emitters" && !filtering
                ? DrawParticleStages(value) : ParticleStage::All;
            if (particleAsset && parentKey == "outputs" && !filtering) DrawParticleOutputSummary(value);
            const bool particleCurve = particleAsset && Vans::FindObjectField(value,"mode") && Vans::FindObjectField(value,"keys");
            const auto previousMode = particleCurve ? Vans::ReadSerializedStringField(value,"mode") : std::string{};
            std::string removedParameter;
            for (auto& [fieldName, fieldValue] : value.objectFields)
            {
                if (particleAsset && fieldName == "nodeId") continue;
                if (particleCurve && !filtering && !ParticleCurveFieldVisible(value,fieldName)) continue;
                if (stage != ParticleStage::All && !ParticleStageContains(stage, fieldName)) continue;
                if (particleAsset && parentKey == "spawn" && !filtering)
                {
                    const auto kind = Vans::ReadSerializedStringField(value,"type","RateOverTime");
                    if ((fieldName=="rate" && kind!="RateOverTime") || (fieldName=="bursts" && kind!="Burst") ||
                        ((fieldName=="eventName" || fieldName=="eventCount") && kind!="Event")) continue;
                }
                if (particleAsset && parentKey == "outputs" && !filtering && !ParticleOutputFieldVisible(value, fieldName)) continue;
                if ((passColor || passDepth) && fieldName == "size")
                    continue;
                if (passColor && (fieldName == "exportChannel" || fieldName == "exportSlot"))
                    continue;
                if (passParameters && !readOnly && query.empty())
                {
                    ImGui::PushID(fieldName.c_str());
                    if (ImGui::SmallButton("Remove"))
                        removedParameter = fieldName;
                    ImGui::SameLine();
                    ImGui::PopID();
                }
                if (snapshotBus && std::find(AudioSnapshotOverrideFields.begin(), AudioSnapshotOverrideFields.end(),
                    fieldName) != AudioSnapshotOverrideFields.end())
                    continue;
                const std::string childPointer = pointer + "/" + EscapePointerToken(fieldName);
                const bool editableLimbId = componentType == "RetargetProfile" && parentKey == "limbMappings";
                const bool identity = (fieldName == "id" && !editableLimbId) || fieldName == "guid" ||
                    fieldName == "sceneGuid" || fieldName == "schemaVersion" ||
                    fieldName == "version" || fieldName == "importer" ||
                    fieldName == "assetKind" ||
					(fieldName == "module" && particleAsset);
                changed |= DrawSerializedValue(
                    fieldName,
                    fieldValue,
                    childPointer,
                    readOnly || (identity && !passParameters) ||
                        (instanceInput && (fieldName == "name" || fieldName == "role" ||
                            fieldName == "layout" || fieldName == "stride")),
                    componentType,
                    passDepth ? "depth" : passColor ? "color" : semanticParent,
                    query);
            }
            if (particleCurve && previousMode!=Vans::ReadSerializedStringField(value,"mode"))
                SeedParticleCurve(value);
            if (!removedParameter.empty())
            {
                Vans::EraseSerializedObjectField(value, removedParameter);
                changed = true;
            }
            if (passParameters && !readOnly && query.empty())
            {
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::InputTextWithHint("##ParameterName", "Parameter Name", &m_RenderPassParameterName);
                ImGui::BeginDisabled(m_RenderPassParameterName.empty() || value.objectFields.size() >= 64 ||
                    Vans::FindObjectField(value, m_RenderPassParameterName));
                if (ImGui::SmallButton("Add Parameter"))
                {
                    std::int64_t afterLast = 0;
                    for (const auto& [name, entry] : value.objectFields)
                    {
                        const auto* offset = Vans::FindObjectField(entry, "offset");
                        const auto* numbers = Vans::FindObjectField(entry, "value");
                        if (offset && numbers && offset->intValue >= 0 && offset->intValue <= 65280 &&
                            numbers->arrayItems.size() <= 64)
                            afterLast = std::max(afterLast, offset->intValue +
                                static_cast<std::int64_t>((numbers->arrayItems.size() + 3) / 4) * 16);
                    }
                    Vans::SetSerializedObjectField(value, m_RenderPassParameterName, RenderPassValue::Object({
                        {"offset", RenderPassValue::Int(afterLast <= 65280 ? afterLast : 0)},
                        {"value", RenderPassValue::Array({RenderPassValue::Float(0)})}
                    }));
                    m_RenderPassParameterName.clear();
                    changed = true;
                }
                ImGui::EndDisabled();
            }
            if (passTargets && !readOnly && query.empty())
            {
                auto& colors = *Vans::FindObjectField(value, "color");
                ImGui::BeginDisabled(colors.arrayItems.size() >= 4);
                if (ImGui::SmallButton("Add Color Target"))
                {
                    colors.arrayItems.push_back(DefaultRenderPassTarget(false,
                        NextRenderPassName(colors, "color"), sharedSize));
                    changed = true;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (Vans::FindObjectField(value, "depth"))
                {
                    if (ImGui::SmallButton("Remove Depth Target"))
                    {
                        Vans::EraseSerializedObjectField(value, "depth");
                        changed = true;
                    }
                }
                else if (ImGui::SmallButton("Add Depth Target"))
                {
                    Vans::SetSerializedObjectField(value, "depth",
                        DefaultRenderPassTarget(true, NextRenderPassName(colors, "depth"), sharedSize));
                    changed = true;
                }
            }
            if (passColor)
            {
                const auto currentChannel = Vans::ReadSerializedStringField(value, "exportChannel");
                auto channel = RenderPassValue::String(currentChannel);
                if (DrawSerializedValue("exportChannel", channel, pointer + "/exportChannel",
                    readOnly, componentType, parentKey, query))
                {
                    if (channel.stringValue.empty())
                    {
                        Vans::EraseSerializedObjectField(value, "exportChannel");
                        Vans::EraseSerializedObjectField(value, "exportSlot");
                    }
                    else
                    {
                        Vans::SetSerializedObjectField(value, "exportChannel", std::move(channel));
                        EnsureSerializedField(value, "exportSlot", RenderPassValue::Int(0));
                    }
                    changed = true;
                }
                if (auto* slot = Vans::FindObjectField(value, "exportSlot"))
                    changed |= DrawSerializedValue("exportSlot", *slot, pointer + "/exportSlot",
                        readOnly, componentType, parentKey, query);
            }
            if (snapshotBus)
                changed |= DrawAudioSnapshotOverrides(value, readOnly, query);
			if (!readOnly && Lower(componentType) == "localvolumetricfog" &&
				Lower(label) == "flow")
			{
				const float speed = ReadSerializedFloatOr(
					Vans::FindObjectField(value, "speedMetersPerSecond"), 0.0f);
				const float distance = ReadSerializedFloatOr(
					Vans::FindObjectField(value, "loopDistanceMeters"), 1.0f);
				const Vans::VansSerializedValue* source =
					Vans::FindObjectField(value, "source");
				const bool hasFlowTexture = source &&
					!ReadLocalFogFieldAssetGuid(*source).empty();
				if (speed > 1.0e-6f && hasFlowTexture)
					ImGui::TextDisabled(
						"Flow-map phase duration: %.2f s", distance / speed);
				else if (speed > 1.0e-6f)
					ImGui::TextDisabled(
						"Fallback direction continuously advects Detail Noise");
				else
					ImGui::TextDisabled("Flow is static while speed is zero");
			}
            ImGui::TreePop();
        }
        break;
    }
    case Vans::VansSerializedValue::Kind::Array:
    {
        const bool attachmentGuideReferences = componentType == "HairPhysics" && label == "guides" &&
            pointer.find("/attachments/") != std::string::npos;
        const bool passParameterValue = renderPass && label == "value" &&
            pointer.rfind("/asset/parameters/", 0) == 0;
        const bool numericVector = !passParameterValue && componentType != "Cloth" &&
            !attachmentGuideReferences && value.arrayItems.size() >= 2 && value.arrayItems.size() <= 4 &&
            std::all_of(value.arrayItems.begin(), value.arrayItems.end(),
                [](const Vans::VansSerializedValue& item)
                {
                    return item.kind == Vans::VansSerializedValue::Kind::Int ||
                        item.kind == Vans::VansSerializedValue::Kind::Float;
                });
        float trackMin=0, trackMax=1, trackStep=0;
        const bool track = particleAsset && !readOnly && !filtering &&
            (label=="curve" || label=="keys" || label=="minKeys" || label=="maxKeys" || label=="stops") &&
            ParticleAssetScalarLimits(m_ParticleSchema,pointer+"/0/t",trackMin,trackMax,trackStep);
        if (track)
        {
            ImGui::TextDisabled("%s", FriendlyLabel(label).c_str());
            changed |= DrawParticleTrack(value,label=="stops",trackMax,
                pointer.find("/angle/")!=std::string::npos || pointer.find("/angularVelocity/")!=std::string::npos);
        }
        else if (numericVector)
        {
            std::array<float, 4> values{};
            for (std::size_t i = 0; i < value.arrayItems.size(); ++i)
                values[i] = static_cast<float>(Vans::ReadSerializedNumber(value.arrayItems[i]));

            const char* transformCaption = componentType == "Transform" ? TransformFieldCaption(label) : nullptr;
            if (transformCaption)
                VansEditorWidgets::BeginProperty(transformCaption);
            else
                BeginProperty(label);
            if (readOnly)
            {
                std::string display = "[";
                for (std::size_t i = 0; i < value.arrayItems.size(); ++i)
                {
                    if (i > 0)
                        display += ", ";
                    display += std::to_string(values[i]);
                }
                display += "]";
                ImGui::TextDisabled("%s", display.c_str());
            }
            else if ((Lower(label) == "rotation" ||
                (componentType == "RetargetProfile" && label == "outputRotation")) &&
                value.arrayItems.size() == 4)
            {
                const glm::quat quaternion(values[3], values[0], values[1], values[2]);
                glm::vec3 euler = glm::degrees(glm::eulerAngles(quaternion));
                if (VansEditorWidgets::VectorProperty("##value", &euler.x, 3, 0.25f, -360.0f, 360.0f, "%.2f"))
                {
                    const glm::quat edited = glm::quat(glm::radians(euler));
                    value.arrayItems[0] = Vans::VansSerializedValue::Float(edited.x);
                    value.arrayItems[1] = Vans::VansSerializedValue::Float(edited.y);
                    value.arrayItems[2] = Vans::VansSerializedValue::Float(edited.z);
                    value.arrayItems[3] = Vans::VansSerializedValue::Float(edited.w);
                    changed = true;
                }
            }
            else if (IsColorField(label) && (value.arrayItems.size() == 3 || value.arrayItems.size() == 4))
            {
                const bool edited = value.arrayItems.size() == 3
                    ? ImGui::ColorEdit3("##value", values.data())
                    : ImGui::ColorEdit4("##value", values.data());
                if (edited)
                {
                    for (std::size_t i = 0; i < value.arrayItems.size(); ++i)
                        value.arrayItems[i] = Vans::VansSerializedValue::Float(values[i]);
                    changed = true;
                }
            }
            else
            {
                bool edited = false;
                if (componentType == "HairPhysics" || componentType == "RagdollProfile")
                    edited = VansEditorWidgets::VectorProperty("##value", values.data(),
                        static_cast<int>(value.arrayItems.size()), 0.001f, 0.0f, 0.0f, "%.5f");
                else
                {
                    if (value.arrayItems.size() == 2) edited = VansEditorWidgets::VectorProperty("##value", values.data(), 2, 0.05f);
                    if (value.arrayItems.size() == 3) edited = VansEditorWidgets::VectorProperty("##value", values.data(), 3, 0.05f);
                    if (value.arrayItems.size() == 4) edited = VansEditorWidgets::VectorProperty("##value", values.data(), 4, 0.05f);
                }
                if (edited)
                {
                    for (std::size_t i = 0; i < value.arrayItems.size(); ++i)
                        value.arrayItems[i] = Vans::VansSerializedValue::Float(values[i]);
                    changed = true;
                }
            }
        }
        else if (ImGui::TreeNodeEx(FriendlyLabel(label).c_str(),
            componentType == "HairPhysics" || compactCollection ? ImGuiTreeNodeFlags_None : ImGuiTreeNodeFlags_DefaultOpen))
        {
            const bool particleStack = particleAsset && (label == "initialize" || label == "update");
            const bool terrainSplats = terrainAsset && pointer == "/asset/splatmaps";
            const bool terrainLayers = terrainAsset && pointer == "/asset/layers";
            const bool fixedArity = terrainSplats || (componentType == "RetargetProfile" && label == "sourceBones") ||
                (componentType == "RagdollProfile" && (label == "linear_motion" ||
                    label == "drive_position_enabled" || label == "drive_velocity_enabled" ||
                    parentKey == "disabled_collision_pairs"));
            for (std::size_t index = 0; index < value.arrayItems.size();)
            {
                std::string elementLabel = CollectionEntryLabel(label, value.arrayItems[index], index);
                if (particleStack || (particleAsset && (pointer == "/asset/emitters" || label == "outputs")))
                {
                    const auto& entry = value.arrayItems[index];
                    const auto name = Vans::ReadSerializedStringField(entry, particleStack ? "module" : label == "outputs" ? "type" : "name");
                    if (!name.empty()) elementLabel = std::to_string(index + 1) + "  " + name;
                    if (!Vans::ReadSerializedBoolField(entry, "enabled", true)) elementLabel += u8"  (已停用)";
                }
                if (terrainLayers)
                    elementLabel = Vans::ReadSerializedStringField(value.arrayItems[index], "name", elementLabel);
                if (renderPass && (pointer == "/asset/targets/color" || pointer == "/asset/buffers" ||
                    pointer == "/asset/textures"))
                    elementLabel = Vans::ReadSerializedStringField(value.arrayItems[index], "name", elementLabel);
                if (renderPass && pointer == "/asset/shaders")
                    elementLabel = "Shader " + std::to_string(index + 1);
                if (terrainSplats)
                    elementLabel = "Splat " + std::to_string(index);
                else if (fixedArity && index < 3)
                {
                    static constexpr const char* limbLabels[]{"Root", "Middle", "Tip"};
                    static constexpr const char* axisLabels[]{"X", "Y", "Z"};
                    static constexpr const char* pairLabels[]{"First Bone", "Second Bone"};
                    elementLabel = label == "sourceBones" ? limbLabels[index] :
                        parentKey == "disabled_collision_pairs" && index < 2 ? pairLabels[index] : axisLabels[index];
                }
                if (!MatchesSerializedProperty(elementLabel, value.arrayItems[index], query, audioSnapshot) &&
                    !(audioSnapshot && label == "buses" && MatchesAudioSnapshotOverride(query)))
                {
                    ++index;
                    continue;
                }
                const std::string elementPointer = pointer + "/" + std::to_string(index);
                if (!readOnly && !fixedArity)
                {
                    ImGui::PushID(elementPointer.c_str());
                    if (((particleStack || (particleAsset && label == "outputs")) && !filtering) || (componentType == "Cloth" && label == "pins") ||
                        (renderPass && pointer == "/asset/shaders"))
                    {
                        ImGui::BeginDisabled(index==0);
                        const bool moveUp = ImGui::SmallButton("Up");
                        ImGui::EndDisabled();ImGui::SameLine();
                        ImGui::BeginDisabled(index+1==value.arrayItems.size());
                        const bool moveDown = ImGui::SmallButton("Down");
                        ImGui::EndDisabled();ImGui::SameLine();
                        if (moveUp || moveDown)
                        {
                            std::swap(value.arrayItems[index],value.arrayItems[moveUp ? index-1 : index+1]);
                            changed = true;
                            ImGui::PopID();
                            break;
                        }
                    }
                    const bool requiredPassEntry = renderPass &&
                        (((pointer == "/asset/shaders" || passParameterValue) && value.arrayItems.size() == 1) ||
                         (pointer == "/asset/buffers" &&
                             Vans::ReadSerializedStringField(value.arrayItems[index], "role") == "instanceInput"));
                    ImGui::BeginDisabled(requiredPassEntry || (terrainLayers && value.arrayItems.size() == 1));
                    const bool remove = ImGui::SmallButton("Remove");
                    ImGui::EndDisabled();
                    if (remove)
                    {
                        value.arrayItems.erase(value.arrayItems.begin() + static_cast<std::ptrdiff_t>(index));
                        changed = true;
                        ImGui::PopID();
                        continue;
                    }
                    ImGui::SameLine();
                    ImGui::PopID();
                }
                changed |= DrawSerializedValue(
                    elementLabel,
                    value.arrayItems[index],
                    elementPointer,
                    readOnly,
                    componentType,
                    label,
                    query);
                ++index;
            }
            if (!readOnly && !fixedArity)
            {
                if (componentType == "Vehicle" && label == "tireObjects" && ImGui::BeginMenu("Add Tire"))
                {
                    if (const auto* document = m_SceneDocuments.Document())
                    {
                        const auto snapshot = document->CreateSnapshot();
                        std::set<std::string> names;
                        if (const auto* entities = Vans::FindObjectField(snapshot.Root(), "entities"))
                            for (const auto& entity : entities->arrayItems)
                            {
                                const auto name = Vans::ReadSerializedStringField(entity, "name");
                                if (!name.empty() && names.insert(name).second && ImGui::MenuItem(name.c_str()))
                                {
                                    value.arrayItems.push_back(Vans::VansSerializedValue::String(name));
                                    changed = true;
                                }
                            }
                    }
                    ImGui::EndMenu();
                }
                if(const auto* field=NavigationField(m_NavigationSchema,componentType,label,m_NavigationActiveMap))
                {
                    if(!field->choices.empty() && ImGui::BeginMenu("Add Item"))
                    {
                        for(const auto& choice:field->choices)
                        {
                            const bool present=std::any_of(value.arrayItems.begin(),value.arrayItems.end(),[&](const auto& item)
                            { return Vans::SerializedValuesEqual(item,choice.value); });
                            if(ImGui::MenuItem(choice.label.c_str(),nullptr,false,!present))
                            { value.arrayItems.push_back(choice.value); changed=true; }
                        }
                        ImGui::EndMenu();
                    }
                    if(!field->arrayElement.IsNull())
                    {
                        ImGui::BeginDisabled(value.arrayItems.size()>=64);
                        if(ImGui::SmallButton("Add Vertex"))
                        { value.arrayItems.push_back(field->arrayElement); changed=true; }
                        ImGui::EndDisabled();
                    }
                }
                if (renderPass && query.empty())
                {
                    using Value = RenderPassValue;
                    const bool boundCollection = pointer == "/asset/buffers" || pointer == "/asset/textures";
                    const bool bindingsFull = boundCollection && m_AssetDocuments &&
                        NextRenderPassBinding(m_AssetDocuments->sourceDocument.SerializedRootSnapshot()) >
                            Vans::VansProjectRenderPassDescriptorBindingLimit;
                    const auto add = [&](const char* caption, std::size_t maximum, auto makeEntry)
                    {
                        const bool canAdd = value.arrayItems.size() < maximum && !bindingsFull;
                        ImGui::BeginDisabled(!canAdd);
                        if (ImGui::SmallButton(caption) && canAdd)
                        {
                            value.arrayItems.push_back(makeEntry());
                            changed = true;
                        }
                        ImGui::EndDisabled();
                        if (bindingsFull && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                            ImGui::SetTooltip("Descriptor bindings 1–31 are all in use.");
                    };
                    if (pointer == "/asset/shaders")
                        add("Add Shader", 64, [] { return Value::Object({}); });
                    else if (pointer == "/asset/filter/layers")
                        add("Add Layer", 64, [] { return Value::String({}); });
                    else if (pointer == "/asset/buffers")
                        add("Add Buffer", Vans::VansProjectRenderPassBufferLimit, [&] {
                            return DefaultRenderPassBuffer(NextRenderPassName(value, "buffer"), false, 0);
                        });
                    else if (pointer == "/asset/textures")
                        add("Add Texture", Vans::VansProjectRenderPassSampledTextureLimit, [&] {
                            return Value::Object({{"name", Value::String(NextRenderPassName(value, "texture"))},
                                {"asset", Value::Object({})}, {"binding", Value::Int(0)}});
                        });
                    else if (passParameterValue)
                        add("Add Component", 64, [] { return Value::Float(0); });
                }
				if (particleStack) changed |= DrawParticleModuleAddMenu(value, label, m_ParticleSchema, m_ParticleModuleFilter);
				if (std::optional<Vans::VansSerializedValue> defaultElement =
					DefaultSerializedArrayElement(label, pointer, componentType, m_ParticleSchema))
                {
					const std::string loweredLabel = Lower(label);
					const std::string buttonLabel = loweredLabel == "rules" ? "Add Rule" :
						(loweredLabel == "buses" ? "Add Bus" : "Add Item");
                    if (ImGui::SmallButton(buttonLabel.c_str()))
                    {
                        value.arrayItems.push_back(std::move(*defaultElement));
                        changed = true;
                    }
                }
            }
            ImGui::TreePop();
        }
        break;
    }
    case Vans::VansSerializedValue::Kind::Bool:
    {
        bool edited = value.boolValue;
        BeginProperty(label);
        if (readOnly)
            ImGui::TextDisabled(edited ? "Enabled" : "Disabled");
        else if (ImGui::Checkbox("##value", &edited))
        {
            value = Vans::VansSerializedValue::Bool(edited);
            changed = true;
        }
        break;
    }
    case Vans::VansSerializedValue::Kind::Int:
    {
        std::int64_t edited = value.intValue;
        float minValue = 0.0f;
        float maxValue = 0.0f;
        float speed = 0.05f;
        BeginProperty(label);
        if (readOnly)
        {
            ImGui::TextDisabled("%lld", static_cast<long long>(edited));
        }
        else if (pointer == "/meta/settings/maxResidentDimension" ||
            (renderPass && ((label == "offset" && pointer.rfind("/asset/parameters/", 0) == 0) ||
                (label == "stride" && pointer.rfind("/asset/buffers/", 0) == 0))))
        {
            const std::int64_t step = renderPass ? 16 : 256;
            if (ImGui::InputScalar("##value", ImGuiDataType_S64, &edited, &step))
            {
                value = Vans::VansSerializedValue::Int(edited);
                changed = true;
            }
            if (renderPass)
                ImGui::SetItemTooltip("Byte count, aligned to 16");
            else
                ImGui::SetItemTooltip("0 = original resolution; positive values cap the longest GPU mip edge in pixels");
        }
        else if (IsNormalizedField(label))
        {
            float normalized = static_cast<float>(edited);
            if (ImGui::SliderFloat("##value", &normalized, 0.0f, 1.0f, "%.3f"))
            {
                value = Vans::VansSerializedValue::Float(normalized);
                changed = true;
            }
        }
        else if (AudioControlAssetScalarLimits(label, pointer, componentType, minValue, maxValue, speed))
        {
            float numeric = static_cast<float>(edited);
            if (ImGui::DragFloat("##value", &numeric, speed, minValue, maxValue, "%.3f"))
            {
                value = Vans::VansSerializedValue::Float(std::clamp(numeric, minValue, maxValue));
                changed = true;
            }
        }
        else if (AudioScalarLimits(label, parentKey, minValue, maxValue, speed))
        {
            float numeric = static_cast<float>(edited);
            if (ImGui::DragFloat("##value", &numeric, speed, minValue, maxValue, "%.3f"))
            {
                value = Vans::VansSerializedValue::Float(std::clamp(numeric, minValue, maxValue));
                changed = true;
            }
        }
        else if (AudioReverbZoneScalarLimits(label, componentType, minValue, maxValue, speed))
        {
            float numeric = static_cast<float>(edited);
            if (ImGui::DragFloat("##value", &numeric, speed, minValue, maxValue, "%.3f"))
            {
                value = Vans::VansSerializedValue::Float(std::clamp(numeric, minValue, maxValue));
                changed = true;
            }
        }
		else if (componentType == "SparseVolume" && (label == "firstFrame" || label == "lastFrame"))
		{
			const int lo = label == "lastFrame" ? -1 : 0;
			int frame = static_cast<int>(std::clamp<std::int64_t>(edited, lo, 16383));
			if (ImGui::DragInt("##value", &frame, .2f, lo, 16383, "%d", ImGuiSliderFlags_AlwaysClamp))
			{
				value = Vans::VansSerializedValue::Int(frame);
				changed = true;
			}
			if (lo == -1) ImGui::SetItemTooltip(u8"-1 播放到素材末帧");
		}
		else if (VolumeScalarLimits(label, componentType,
			minValue, maxValue, speed))
		{
			float numeric = static_cast<float>(edited);
			if (ImGui::DragFloat("##value", &numeric, speed, minValue, maxValue, "%.3f"))
			{
				value = Vans::VansSerializedValue::Float(std::clamp(numeric, minValue, maxValue));
				changed = true;
			}
		}
        else if (particleAsset && ParticleAssetScalarLimits(m_ParticleSchema, pointer,
            minValue, maxValue, speed))
        {
            float numeric = static_cast<float>(edited);
            if (ImGui::DragFloat("##value", &numeric, speed, minValue, maxValue, "%.3f"))
            {
                value = Vans::VansSerializedValue::Float(
                    std::clamp(numeric, minValue, maxValue));
                changed = true;
            }
        }
        else if (AudioComponentScalarLimits(label, componentType, minValue, maxValue, speed))
        {
            float numeric = static_cast<float>(edited);
            if (ImGui::DragFloat("##value", &numeric, speed, minValue, maxValue, "%.3f"))
            {
                value = Vans::VansSerializedValue::Int(
                    static_cast<std::int64_t>(std::clamp(numeric, minValue, maxValue)));
                changed = true;
            }
        }
        else if (MaterialScalarLimits(label, parentKey, minValue, maxValue, speed))
        {
            float numeric = static_cast<float>(edited);
            if (ImGui::DragFloat("##value", &numeric, speed, minValue, maxValue, "%.3f"))
            {
                value = Vans::VansSerializedValue::Float(std::clamp(numeric, minValue, maxValue));
                changed = true;
            }
        }
        else if (ShouldUseFloatControl(label, parentKey))
        {
            float numeric = static_cast<float>(edited);
            if (ImGui::DragFloat("##value", &numeric, 0.05f, 0.0f, 0.0f, "%.3f"))
            {
                value = Vans::VansSerializedValue::Float(numeric);
                changed = true;
            }
        }
        else
        {
            const std::int64_t step = 1;
            if (ImGui::InputScalar("##value", ImGuiDataType_S64, &edited, &step))
            {
                value = Vans::VansSerializedValue::Int(edited);
                changed = true;
            }
        }
        break;
    }
    case Vans::VansSerializedValue::Kind::Float:
    {
        float edited = static_cast<float>(value.floatValue);
        float minValue = 0.0f;
        float maxValue = 0.0f;
        float speed = 0.05f;
        BeginProperty(label);
        if (readOnly)
            ImGui::TextDisabled("%.4f", edited);
        else if (componentType == "HairPhysics" || componentType == "Cloth" ||
            componentType == "RagdollProfile")
        {
            // Compliance and fixed timestep need scientific precision; the
            // generic three-decimal drag would round useful values to zero.
            double precise = value.floatValue;
            const auto flags = componentType == "RagdollProfile" ? ImGuiInputTextFlags_None :
                ImGuiInputTextFlags_EnterReturnsTrue;
            if (ImGui::InputDouble("##value", &precise, 0.0, 0.0, "%.7g", flags))
            {
                value = Vans::VansSerializedValue::Float(precise);
                changed = true;
            }
        }
        else if (VehicleScalarLimits(label, componentType, minValue, maxValue, speed))
        {
            if (ImGui::DragFloat("##value", &edited, speed, minValue, maxValue, "%.3f"))
            {
                value = Vans::VansSerializedValue::Float(std::clamp(edited, minValue, maxValue));
                changed = true;
            }
        }
        else if (IsNormalizedField(label))
        {
            if (ImGui::SliderFloat("##value", &edited, 0.0f, 1.0f, "%.3f"))
            {
                value = Vans::VansSerializedValue::Float(edited);
                changed = true;
            }
        }
        else if (AudioControlAssetScalarLimits(label, pointer, componentType, minValue, maxValue, speed))
        {
            if (ImGui::DragFloat("##value", &edited, speed, minValue, maxValue, "%.3f"))
            {
                value = Vans::VansSerializedValue::Float(std::clamp(edited, minValue, maxValue));
                changed = true;
            }
        }
        else if (AudioScalarLimits(label, parentKey, minValue, maxValue, speed))
        {
            if (ImGui::DragFloat("##value", &edited, speed, minValue, maxValue, "%.3f"))
            {
                value = Vans::VansSerializedValue::Float(std::clamp(edited, minValue, maxValue));
                changed = true;
            }
        }
        else if (AudioReverbZoneScalarLimits(label, componentType, minValue, maxValue, speed))
        {
            if (ImGui::DragFloat("##value", &edited, speed, minValue, maxValue, "%.3f"))
            {
                value = Vans::VansSerializedValue::Float(std::clamp(edited, minValue, maxValue));
                changed = true;
            }
        }
		else if (VolumeScalarLimits(label, componentType,
			minValue, maxValue, speed))
		{
			if (ImGui::DragFloat("##value", &edited, speed, minValue, maxValue, "%.3f"))
			{
				value = Vans::VansSerializedValue::Float(std::clamp(edited, minValue, maxValue));
				changed = true;
			}
		}
        else if (particleAsset && ParticleAssetScalarLimits(m_ParticleSchema, pointer,
            minValue, maxValue, speed))
        {
            if (ImGui::DragFloat("##value", &edited, speed, minValue, maxValue, "%.3f"))
            {
                value = Vans::VansSerializedValue::Float(
                    std::clamp(edited, minValue, maxValue));
                changed = true;
            }
        }
        else if (MaterialScalarLimits(label, parentKey, minValue, maxValue, speed))
        {
            if (ImGui::DragFloat("##value", &edited, speed, minValue, maxValue, "%.3f"))
            {
                value = Vans::VansSerializedValue::Float(std::clamp(edited, minValue, maxValue));
                changed = true;
            }
        }
        else if (ImGui::DragFloat("##value", &edited, 0.05f, 0.0f, 0.0f, "%.3f"))
        {
            value = Vans::VansSerializedValue::Float(edited);
            changed = true;
        }
        break;
    }
    case Vans::VansSerializedValue::Kind::String:
    {
        const std::string current = value.stringValue;
        BeginProperty(label);
        if (readOnly)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", current.c_str());
            ImGui::PopStyleColor();
        }
        else if(const auto* field=NavigationField(m_NavigationSchema,componentType,parentKey=="data"?label:parentKey,m_NavigationActiveMap))
        {
            const auto choice=std::find_if(field->choices.begin(),field->choices.end(),[&](const auto& item){return Vans::SerializedValuesEqual(item.value,value);});
            const auto& caption=choice==field->choices.end()?current:choice->label;
            if(ImGui::BeginCombo("##value",caption.c_str()))
            {
                for(const auto& item:field->choices) if(ImGui::Selectable(item.label.c_str(),Vans::SerializedValuesEqual(item.value,value)))
                { value=item.value; changed=true; }
                ImGui::EndCombo();
            }
        }
        else if (Lower(label) == "layer")
        {
            if (ImGui::BeginCombo("##value", current.c_str()))
            {
                for (const std::string& option : m_CollisionLayerNames)
                {
                    if (ImGui::Selectable(option.c_str(), current == option))
                    {
                        value = Vans::VansSerializedValue::String(option);
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
        }
        else if (const auto* options = AudioReverbZoneShapeOptions(label, componentType))
        {
            if (ImGui::BeginCombo("##value", current.c_str()))
            {
                for (const char* option : *options)
                {
                    if (ImGui::Selectable(option, current == option))
                    {
                        value = Vans::VansSerializedValue::String(option);
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
        }
		else if (const auto* options = LocalVolumetricFogEnumOptions(
			label, componentType, pointer))
		{
			if (ImGui::BeginCombo("##value", current.c_str()))
			{
				for (const char* option : *options)
				{
					if (ImGui::Selectable(option, current == option))
					{
						value = Vans::VansSerializedValue::String(option);
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
		}
		else if (const auto* options = particleAsset ? ParticleAssetEnumOptions(m_ParticleSchema, pointer) : nullptr)
		{
			if (ImGui::BeginCombo("##value", current.c_str()))
			{
				for (const auto& option : *options)
				{
					if (ImGui::Selectable(option.c_str(), current == option))
					{
						value = Vans::VansSerializedValue::String(option);
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
		}
		else if (const auto* options = ProfileEnumOptions(componentType, parentKey, label))
        {
            if (ImGui::BeginCombo("##value", current.c_str()))
            {
                for (const char* option : *options)
                    if (ImGui::Selectable(option, current == option) && current != option)
                    {
                        value = Vans::VansSerializedValue::String(option);
                        changed = true;
                    }
                ImGui::EndCombo();
            }
        }
        else if (IsAudioMixAsset(componentType) &&
            (label == "bus" || label == "triggerBus" || label == "targetBus"))
        {
            auto name = current;
            if (DrawAudioBusName(name))
            {
                value = Vans::VansSerializedValue::String(std::move(name));
                changed = true;
            }
        }
        else if (const auto* options = EnumOptions(label, componentType, parentKey))
        {
            if (ImGui::BeginCombo("##value", current.c_str()))
            {
                for (const char* option : *options)
                {
                    if (ImGui::Selectable(option, current == option))
                    {
                        value = Vans::VansSerializedValue::String(option);
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
        }
        else
        {
            char buffer[1024]{};
            CopyToImGuiBuffer(buffer, sizeof(buffer), current);
            if (ImGui::InputText("##value", buffer, sizeof(buffer)))
            {
                value = Vans::VansSerializedValue::String(buffer);
                changed = true;
            }
        }
        break;
    }
    case Vans::VansSerializedValue::Kind::Null:
    default:
        BeginProperty(label);
        ImGui::TextDisabled("None");
        break;
    }
    ImGui::PopID();
    return changed;
}

bool VansInspectorWindow::Impl::DrawClothData(Vans::EditorAPI::IClothEditorAPI& api,
    Vans::VansSerializedValue& data,const std::string& componentGuid,const std::string& pointer)
{
    using Value=Vans::VansSerializedValue;
    const auto entityGuid=Vans::VansEditorSelectionService::Get().EntityGuid();
    if (!m_ClothDraft || m_ClothDraft->entityGuid!=entityGuid || m_ClothDraft->componentGuid!=componentGuid ||
        !Vans::SerializedValuesEqual(m_ClothDraft->original,data))
    {
        m_ClothDraft=ClothDraft{};
        auto& draft=*m_ClothDraft;draft.entityGuid=entityGuid;draft.componentGuid=componentGuid;
        draft.original=draft.edited=data;
        api.GetClothAuthoringMesh(entityGuid,draft.mesh,draft.error);
    }
    auto& draft=*m_ClothDraft;
    const auto status=api.GetClothStatus(entityGuid);
    ImGui::TextWrapped("Edit pins, explicit seams, stable animation references and manual collision proxies below. Apply commits one undoable component edit.");
    ImGui::BeginDisabled(!status.configured);
    if (ImGui::Button(status.preview?"Stop Cloth Preview":"Preview Cloth"))
        api.SetClothPreview(entityGuid,!status.preview,!status.preview,draft.error);
    VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Reset Cloth").x + ImGui::GetStyle().FramePadding.x * 2);
    if (ImGui::Button("Reset Cloth")) api.SetClothPreview(entityGuid,status.preview,true,draft.error);
    ImGui::EndDisabled();
    ImGui::TextWrapped("Fixed ticks %u | Integration samples %u",status.steps,status.substeps);
    ImGui::TextWrapped("Microsteps %u | Material sweeps %u | Contact passes %u | Retries %u",
        status.microsteps,status.materialSweeps,status.contactIterations,status.retries);
    ImGui::TextWrapped("Candidates %llu | Sweeps tested %llu | Scratch %llu KiB",
        status.candidatePairs,status.continuousTests,status.scratchBytes/1024);
    ImGui::TextWrapped("Strain %.4f | Gap %.3f mm | Dropped %.4f s | Unconsumed %.4f s",
        status.maximumStrain,1000*status.minimumGap,status.droppedSeconds,status.unconsumedSeconds);
    if(status.maximumStretchRatio)
        ImGui::TextWrapped("Contacts %u | Stretch %.4f",status.contacts,*status.maximumStretchRatio);
    else ImGui::TextWrapped("Contacts %u | Stretch unavailable",status.contacts);
    ImGui::TextWrapped("Presentation corrections %u | Maximum %.6f m",status.presentationCorrections,status.maximumPresentationCorrection);
    VansEditorWidgets::PropertyRow("Simulation detail", [&] { return ImGui::SliderFloat("##detail",&draft.simulationBake.triangleRatio,.05f,1.f,"%.2f"); });
    VansEditorWidgets::PropertyRow("Maximum surface error (m)", [&] { return ImGui::InputFloat("##error",&draft.simulationBake.maximumErrorMeters,.001f,.005f,"%.4f"); });
    if(ImGui::Button("Bake Simulation Mesh"))
    {
        Value baked;
        if(api.BakeClothSimulationMesh(entityGuid,draft.edited,draft.simulationBake,baked,draft.error))draft.edited=std::move(baked);
    }
    VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Use Source Simulation").x + ImGui::GetStyle().FramePadding.x * 2);
    if(ImGui::Button("Use Source Simulation"))
        if(auto* meshBinding=Vans::FindObjectField(draft.edited,"meshBinding"))
            if(auto* simulation=Vans::FindObjectField(*meshBinding,"simulationMesh"))*simulation=Value{};
    if (!status.diagnostic.empty()) ImGui::TextWrapped("%s",status.diagnostic.c_str());
    auto* binding=Vans::FindObjectField(draft.edited,"meshBinding");
    auto* attachment=Vans::FindObjectField(draft.edited,"attachment");
    if (binding && attachment)
    {
        auto* pins=Vans::FindObjectField(*binding,"pins");
        auto* groups=Vans::FindObjectField(*binding,"weldGroups");
        auto* source=Vans::FindObjectField(*attachment,"animationSource");
        ImGui::Text("Mesh vertices: %u",static_cast<unsigned>(draft.mesh.positions.size()));
        auto& selection=Vans::VansEditorSelectionService::Get();
        bool selecting=selection.ClothVertices() && selection.ClothVertices()->entityGuid==entityGuid;
        if(selecting && selection.ClothVertices()->geometryFingerprint!=draft.mesh.fingerprint)
        {selection.EndClothVertices();selecting=false;}
        if(selecting && selection.ClothVertices()->vertex)draft.vertex=int(*selection.ClothVertices()->vertex);
        if(ImGui::Button(selecting?"Finish Scene vertex selection":"Select vertex in Scene"))
        {
            if(selecting)selection.EndClothVertices();
            else if(api.GetClothAuthoringMesh(entityGuid,draft.mesh,draft.error) &&
                (!status.preview || api.SetClothPreview(entityGuid,false,false,draft.error)))
                selection.BeginClothVertices(entityGuid,draft.mesh.fingerprint);
        }
        if(VansEditorWidgets::PropertyRow("Pin vertex", [&] { return ImGui::InputInt("Pin vertex",&draft.vertex); }) && selecting && draft.vertex>=0 &&
            static_cast<std::size_t>(draft.vertex)<draft.mesh.positions.size())selection.SelectClothVertex(std::uint32_t(draft.vertex));
        const bool vertexValid=draft.vertex>=0 && static_cast<std::size_t>(draft.vertex)<draft.mesh.positions.size();
        if (vertexValid)
        {
            const auto& p=draft.mesh.positions[draft.vertex];
            ImGui::TextWrapped("Model position: %.6f, %.6f, %.6f",p.x,p.y,p.z);
        }
        ImGui::BeginDisabled(!vertexValid || !pins);
        if (ImGui::Button("Pin selected vertex"))
        {
            bool duplicate=false;
            for (const auto& pin:pins->arrayItems)
                if (const auto* index=Vans::FindObjectField(pin,"vertex")) duplicate|=index->intValue==draft.vertex;
            if (duplicate) draft.error="This source vertex is already pinned";
            else pins->arrayItems.push_back(Value::Object({{"id",Value::String(Vans::VansComponentGuid::New().ToString())},
                {"vertex",Value::Int(draft.vertex)},{"influences",Value::Array({})}}));
        }
        ImGui::EndDisabled();
        VansEditorWidgets::PropertyRow("Seam vertex A", [&] { return ImGui::InputInt("Seam vertex A",&draft.seamA); });
        VansEditorWidgets::PropertyRow("Seam vertex B", [&] { return ImGui::InputInt("Seam vertex B",&draft.seamB); });
        if(ImGui::SmallButton("Use selected vertex for A"))draft.seamA=draft.vertex;
        VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Use selected vertex for B").x + ImGui::GetStyle().FramePadding.x * 2);
        if(ImGui::SmallButton("Use selected vertex for B"))draft.seamB=draft.vertex;
        const bool seamValid=groups && draft.seamA>=0 && draft.seamB>=0 && draft.seamA!=draft.seamB &&
            static_cast<std::size_t>(draft.seamA)<draft.mesh.positions.size() && static_cast<std::size_t>(draft.seamB)<draft.mesh.positions.size();
        ImGui::BeginDisabled(!seamValid);
        if (ImGui::Button("Add explicit seam group"))
        {
            std::set<std::int64_t> vertices{draft.seamA,draft.seamB};
            for(std::size_t group=0;group<groups->arrayItems.size();)
            {
                const auto& items=groups->arrayItems[group].arrayItems;
                const bool intersects=std::any_of(items.begin(),items.end(),[&](const auto& v){return vertices.count(v.intValue)>0;});
                if(!intersects){++group;continue;}
                for(const auto& v:items)vertices.insert(v.intValue);
                groups->arrayItems.erase(groups->arrayItems.begin()+static_cast<std::ptrdiff_t>(group));
                group=0;
            }
            std::vector<Value> merged;for(auto v:vertices)merged.push_back(Value::Int(v));
            groups->arrayItems.push_back(Value::Array(std::move(merged)));
        }
        ImGui::EndDisabled();
        if (source && source->IsNull())
        {
            if (ImGui::Button("Bind pins to animation source"))
                *source=Value::Object({{"entityGuid",Value::String("")},{"componentGuid",Value::String("")}});
        }
        else if (source && ImGui::Button("Use Transform pins"))
        {
            *source=Value::Null();
            if (pins) for (auto& pin:pins->arrayItems) Vans::SetSerializedObjectField(pin,"influences",Value::Array({}));
        }
        ImGui::TextWrapped("Animation pins require 1-4 bones with weights totaling one. Parent the Cloth root beneath the selected animation source before applying. Collision proxies may follow bones or sockets through their Transform parent.");
        if (ImGui::Button("Rebind mesh / clear pins"))
        {
            if (api.GetClothAuthoringMesh(entityGuid,draft.mesh,draft.error))
            {
                Vans::SetSerializedObjectField(*binding,"geometryFingerprint",Value::String(draft.mesh.fingerprint));
                if (pins) *pins=Value::Array({});if (groups) *groups=Value::Array({});
                if(auto* simulation=Vans::FindObjectField(*binding,"simulationMesh"))*simulation=Value::Null();
                if (source) *source=Value::Null();
            }
        }
        if(source && !source->IsNull() && pins && ImGui::Button("Normalize pin weights"))
        {
            const auto weight=[](const Value& influence)
            {const auto* w=Vans::FindObjectField(influence,"weight");return w?Vans::ReadSerializedNumber(*w):0.0;};
            for(auto& pin:pins->arrayItems)
                if(auto* influences=Vans::FindObjectField(pin,"influences"))
                {
                    double sum=0;for(const auto& influence:influences->arrayItems)sum+=weight(influence);
                    if(sum>0)for(auto& influence:influences->arrayItems)
                        Vans::SetSerializedObjectField(influence,"weight",Value::Float(weight(influence)/sum));
                }
        }
    }
    if(m_ActiveAPI)
    {
        auto& weatherAPI=static_cast<Vans::EditorAPI::ISceneSettingsEditorAPI&>(*m_ActiveAPI);
        const auto wind=weatherAPI.GetWindWeatherSettings();
        ImGui::TextWrapped("Weather wind: %.2f m/s | X %.2f, Z %.2f",wind.speedMetersPerSecond,wind.directionX,wind.directionZ);
        if(ImGui::SmallButton("Open Scene weather settings"))Vans::VansEditorSelectionService::Get().SelectScene("ClothWeather");
    }
    for (auto& field:draft.edited.objectFields)
        DrawSerializedValue(field.first,field.second,pointer+"/"+field.first,false,"Cloth","data");
    bool applied=false;
    if (ImGui::Button("Apply Cloth Component") && api.ValidateClothData(entityGuid,draft.edited,draft.error))
    {
        data=draft.edited;applied=true;
    }
    VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Discard Cloth Edits").x + ImGui::GetStyle().FramePadding.x * 2);
    if (ImGui::Button("Discard Cloth Edits"))
    {
        draft.edited=data;draft.original=data;draft.error.clear();
        m_EntityEditError.clear();
    }
    if (!draft.error.empty()) ImGui::TextWrapped("%s",draft.error.c_str());
    return applied;
}

bool VansInspectorWindow::Impl::DrawComponent(Vans::EditorAPI::IEngineEditorAPI& api,
    Vans::VansSerializedValue& component,
    const std::string& pointer, std::string_view query, bool& displayed, bool& removeRequested)
{
	Vans::EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI = api;
	Vans::EditorAPI::IAssetEditorAPI& assetAPI = api;
    if (component.kind != Vans::VansSerializedValue::Kind::Object)
        component = Vans::VansSerializedValue::Object({});

    const std::string type = Vans::ReadSerializedStringField(component, "type", "Component");
    std::optional<Vans::VansSerializedValue> scriptDisplayData;
    std::vector<Vans::LuaScriptFieldDescriptor> scriptFieldDescriptors;
    const auto prepareScriptDisplay = [&](const Vans::VansSerializedValue& data) -> Vans::VansSerializedValue&
    {
        if (!scriptDisplayData)
        {
            scriptDisplayData = data;
            MergeLuaScriptFieldDefaults(
                *scriptDisplayData,
                assetAuthoringAPI,
                static_cast<Vans::EditorAPI::IProjectEditorAPI&>(api).GetProjectScriptSearchPaths(),
                &scriptFieldDescriptors);
        }
        return *scriptDisplayData;
    };
    if (MatchesPropertyLabel(type, query))
        query = {};
    else
    {
        const auto* data = Vans::FindObjectField(component, "data");
        if (!data || data->kind != Vans::VansSerializedValue::Kind::Object)
            return false;
        const bool hasMatchingControl = (type == "ModelRenderer" &&
            (MatchesPropertyLabel("Texture Streaming", query) ||
                (Vans::ReadSerializedStringField(*data, "renderType") == "decal" &&
                    MatchesPropertyLabel("Decal Sort Priority", query)))) ||
            (Vans::VansComponentTypeCatalog::HasTrait(type, Vans::VansComponentTypeTrait::Light) &&
                !Vans::FindObjectField(*data, "cookie") && MatchesPropertyLabel("Cookie", query));
        if (!hasMatchingControl &&
            !MatchesSerializedProperty({}, type == "Script" ? prepareScriptDisplay(*data) : *data, query))
            return false;
    }
    displayed = true;
    ImGui::PushID(pointer.c_str());
    bool enabled = Vans::ReadSerializedBoolField(component, "enabled", true);
    const auto header = VansEditorWidgets::ComponentHeader(type.c_str(), enabled);
    bool changed = false;
    if (header.enabledChanged && enabled != Vans::ReadSerializedBoolField(component, "enabled", true))
    {
        Vans::SetSerializedObjectField(component, "enabled", Vans::VansSerializedValue::Bool(enabled));
        changed = true;
    }
    const bool open = header.open;
    if (ImGui::BeginDragDropSource())
    {
        Vans::EditorObjectHandle handle;
        handle.domain = Vans::EditorObjectDomain::SceneComponent;
        handle.guid = Vans::ReadSerializedStringField(component, "id");
        handle.entityGuid = Vans::VansEditorSelectionService::Get().EntityGuid();
        handle.componentGuid = handle.guid;
        handle.componentType = type;
        handle.displayName = type;
        const std::string payload = Vans::SerializeEditorObjectHandle(handle);
        ImGui::SetDragDropPayload(Vans::VansObjectReferenceDragPayloadType,
            payload.c_str(),
            payload.size() + 1);
        ImGui::TextUnformatted(type.c_str());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginPopupContextItem("ComponentMenu"))
    {
        if (type != "Transform" &&
            VansEditorWidgets::MenuItem("Remove Component", u8"移除组件")) removeRequested = true;
        ImGui::TextDisabled("ID: %s", Vans::ReadSerializedStringField(component, "id").c_str());
        ImGui::EndPopup();
    }
    if (open)
    {
        ImGui::Indent(8.0f);
        Vans::VansSerializedValue* data = Vans::FindObjectField(component, "data");
        if (!data || data->kind != Vans::VansSerializedValue::Kind::Object)
        {
            Vans::SetSerializedObjectField(component, "data", Vans::VansSerializedValue::Object({}));
            data = Vans::FindObjectField(component, "data");
        }

        const bool headerChanged = changed;
        changed = false;
        Vans::VansSerializedValue* authoredData = data;
        if (type == "Script")
        {
            // 选择或展开组件不能把脚本发现的缺省值写入场景和 Undo。
            data = &prepareScriptDisplay(*data);
        }

        if (data && data->kind == Vans::VansSerializedValue::Kind::Object)
        {
            if (Vans::VansComponentTypeCatalog::HasTrait(type, Vans::VansComponentTypeTrait::Light) &&
                !Vans::FindObjectField(*data, "cookie") &&
                (query.empty() || MatchesPropertyLabel("Cookie", query)) &&
                ImGui::Button("Add Cookie Settings"))
            {
                const auto defaults = Vans::VansComponentTypeCatalog::CreateDefaultData(type);
                if (const auto* cookie = Vans::FindObjectField(defaults, "cookie"))
                {
                    data->objectFields.emplace_back("cookie", *cookie);
                    changed = true;
                }
            }
            if (type == "Cloth")
                changed |= DrawClothData(api,*data,Vans::ReadSerializedStringField(component,"id"),pointer+"/data");
            if (type == "HairPhysics")
            {
                Vans::EditorAPI::IHairPhysicsEditorAPI& hairAPI = api;
                const auto entityGuid = Vans::VansEditorSelectionService::Get().EntityGuid();
                const auto status = hairAPI.GetHairPhysicsStatus(entityGuid);
                ImGui::TextWrapped("Guide points use model space. V direction selects the scalp end of each card. Generate after changing the guide count or direction.");
                ImGui::TextWrapped("All roots and their tangent segment fully follow the head. rootAttachmentFalloff (0, 1] smoothly releases attachment along the remaining card length; 1 reaches full freedom at the tip. Outer cards receive no additional scalp pins.");
                ImGui::TextWrapped("Scalp attachments belong to individual cards selected by a model-space vertex/UV landmark. Attach inner covering cards; outer cards stay free. Radius/falloff affect only the selected card. Regenerating guides clears attachments.");
                auto* attachments = Vans::FindObjectField(*data, "attachments");
                if (attachments && attachments->kind == Vans::VansSerializedValue::Kind::Array)
                {
                    ImGui::BeginDisabled(attachments->arrayItems.size() >= status.maximumAttachmentRegions);
                    if (ImGui::Button("Add scalp attachment from model"))
                    {
                        Vans::VansSerializedValue region;
                        if (hairAPI.GenerateHairPhysicsAttachment(entityGuid, *data, region, m_Error))
                        { attachments->arrayItems.push_back(std::move(region)); changed = true; }
                    }
                    ImGui::EndDisabled();
                }
                if (ImGui::Button("Generate guides from hair cards"))
                {
                    Vans::VansSerializedValue guides;
                    if (hairAPI.GenerateHairPhysicsGuides(entityGuid, *data, guides, m_Error))
                    {
                        const auto* previous = Vans::FindObjectField(*data, "guides");
                        if (!previous || !Vans::SerializedValuesEqual(*previous, guides))
                        {
                            Vans::SetSerializedObjectField(*data, "guides", std::move(guides));
                            Vans::SetSerializedObjectField(*data, "attachments", Vans::VansSerializedValue::Array({}));
                            changed = true;
                        }
                    }
                }
                ImGui::BeginDisabled(!status.configured);
                if (ImGui::Button(status.preview ? "Stop preview" : "Start preview"))
                    hairAPI.SetHairPhysicsPreview(entityGuid, !status.preview, !status.preview, m_Error);
                VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Reset simulation").x + ImGui::GetStyle().FramePadding.x * 2);
                if (ImGui::Button("Reset simulation"))
                    hairAPI.SetHairPhysicsPreview(entityGuid, status.preview, true, m_Error);
                ImGui::EndDisabled();
                ImGui::TextWrapped("Guides %u | Segments %u | Substeps %u | Contacts %u", status.guides, status.segments, status.steps, status.contacts);
                ImGui::TextWrapped("Additional scalp vertices %u | Additional guide points %u", status.attachedVertices, status.attachedPoints);
                ImGui::TextWrapped("Length ratio %.4f | Colliders %u | Dropped time %.4f s", status.maximumStretchRatio, status.colliders, status.droppedSeconds);
                if (status.unsupportedColliders) ImGui::TextWrapped("%u nearby shapes require sphere/capsule proxies for hair collision.", status.unsupportedColliders);
                if (status.colliderBudgetExceeded) ImGui::TextWrapped("Hair collision query reached its shape budget.");
                if (!status.diagnostic.empty()) ImGui::TextWrapped("%s", status.diagnostic.c_str());
                if (!m_Error.empty()) ImGui::TextWrapped("%s", m_Error.c_str());
            }
			if (type == "Timeline")
			{
				const Vans::VansSerializedValue* timeline = Vans::FindObjectField(*data, "timeline");
				const auto slot = Vans::VansEditorPropertyDescriptorRegistry::ProjectAssetReferenceSlot(
					Vans::EditorAPI::AssetType::Timeline);
				const Vans::EditorObjectHandle handle = timeline
					? Vans::ReadObjectReferenceSlotHandle(*timeline, slot) : Vans::EditorObjectHandle{};
				const auto resolution = handle.guid.empty()
					? Vans::EditorAPI::AssetGuidResolution{}
					: static_cast<Vans::EditorAPI::IAssetEditorAPI&>(api).ResolveAssetGuid(handle.guid);
				ImGui::BeginDisabled(!resolution.found || resolution.sourcePath.empty());
				if (ImGui::Button("Open Timeline Instance", ImVec2(-1.0f, 0.0f)))
					VansEditorWindow::OpenTimelineInstance(
						resolution.sourcePath, Vans::VansEditorSelectionService::Get().EntityGuid());
				ImGui::EndDisabled();
				if (!handle.guid.empty() && !resolution.found)
					ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error), "Timeline asset GUID is missing");
			}
            const bool navigation=type=="NavigationSurface" || type=="NavigationSource" || type=="NavigationModifier" || type=="NavigationAgent" || type=="NavigationObstacle" || type=="NavigationLink";
			if (type == "Animation" && !Vans::FindObjectField(*data, "localAnimators") &&
				ImGui::SmallButton("Add Local Animators"))
			{
				Vans::SetSerializedObjectField(*data, "localAnimators", Vans::VansSerializedValue::Array({}));
				changed = true;
			}
            if(navigation) changed|=DrawNavigationData(api,*data,type,Vans::ReadSerializedStringField(component,"id"),pointer);
            if (type == "ModelRenderer" && MatchesPropertyLabel("Texture Streaming", query))
            {
                using Policy = Vans::VansTextureStreamingNode;
                auto* editor = m_SceneDocuments.EditService();
                const auto policy = Vans::ParseTextureStreamingNode(
                    Vans::ReadSerializedStringField(*data, "textureStreaming", "Inherit"));
                const bool preparing = editor && editor->IsPreparingEdit();
                ImGui::BeginDisabled(!editor || preparing || static_cast<bool>(m_SceneEntityDraft));
                if (VansEditorWidgets::VansPropertyCombo combo{"Texture Streaming",
                    policy ? Vans::TextureStreamingNodeName(*policy) : "Invalid"})
                {
                    for (const auto option : {Policy::Inherit, Policy::Allow, Policy::Resident})
                    {
                        const bool selected = option == policy;
                        const char* name = Vans::TextureStreamingNodeName(option);
                        if (ImGui::Selectable(name, selected) && !selected)
                        {
                            Vans::EditorAPI::IRenderEditorAPI& renderAPI = api;
                            const auto result = editor->Set(Vans::MakeDocumentPropertyPath(
                                Vans::DocumentPropertySpace::Scene, pointer + "/data/textureStreaming"),
                                Vans::VansSerializedValue::String(name),
                                [render = &renderAPI](const auto& candidate, auto publication)
                                {
                                    return render->PrepareSceneRenderResourceEdit(candidate, std::move(publication));
                                });
                            m_HasPreparedSceneEdit = true;
                            m_EntityEditError = result ? std::string{} : result.message;
                            if (!result)
                                VANS_LOG_WARN("[Inspector] " << result.message);
                        }
                        if (selected)
                            ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndDisabled();

            }
            if(!navigation && type!="Cloth") for (auto& [fieldName, fieldValue] : data->objectFields)
            {
                if (type == "ModelRenderer" && fieldName == "textureStreaming")
                    continue;
                if (!MatchesSerializedProperty(fieldName, fieldValue, query))
                    continue;
                if (type == "Script" &&
                    fieldName == "fields" &&
                    fieldValue.kind == Vans::VansSerializedValue::Kind::Object)
                {
                    if (ImGui::TreeNodeEx("Fields", ImGuiTreeNodeFlags_DefaultOpen))
                    {
                        changed |= DrawSerializedLuaScriptFields(
                            fieldValue,
                            scriptFieldDescriptors,
                            pointer + "/data/fields",
                            MatchesPropertyLabel(fieldName, query) ? std::string_view{} : query);
                        ImGui::TreePop();
                    }
                    continue;
                }

                if (type == "ModelRenderer" &&
                    (fieldName == "materialOverrides" || fieldName == "submeshMaterialOverrides") &&
                    fieldValue.kind == Vans::VansSerializedValue::Kind::Object)
                {
                    auto* editor = m_SceneDocuments.EditService();
                    ImGui::BeginDisabled(!editor || editor->IsPreparingEdit() || static_cast<bool>(m_SceneEntityDraft));
                    const auto materialSlot = Vans::VansEditorPropertyDescriptorRegistry::ProjectAssetReferenceSlot(
                        Vans::EditorAPI::AssetType::Material);
                    auto candidate = fieldValue;
                    const auto fieldPath = pointer + "/data/" + fieldName;
                    bool edited = false;
                    if (candidate.objectFields.empty() && fieldName == "materialOverrides")
                    {
                        Vans::VansSerializedValue reference;
                        Vans::NormalizeObjectReferenceSlotValue(reference, materialSlot);
                        if (DrawSerializedAssetReference(&assetAPI, "Material 0", reference,
                            fieldPath + "/default", materialSlot, m_AssetReferenceSearch) &&
                            !Vans::ReadObjectReferenceSlotHandle(reference, materialSlot).guid.empty())
                        {
                            Vans::SetSerializedObjectField(candidate, "default", std::move(reference));
                            edited = true;
                        }
                    }
                    else
                    {
                        std::size_t slotIndex = 0;
                        for (auto& [slotName, slotValue] : candidate.objectFields)
                        {
                            const std::string label = fieldName == "submeshMaterialOverrides"
                                ? "Submesh Material " + slotName : "Material " + std::to_string(slotIndex++);
                            edited |= DrawSerializedAssetReference(&assetAPI, label, slotValue,
                                fieldPath + "/" + EscapePointerToken(slotName), materialSlot, m_AssetReferenceSearch);
                        }
                    }
                    ImGui::EndDisabled();
                    if (edited)
                    {
                        Vans::EditorAPI::IRenderEditorAPI& renderAPI = api;
                        const auto result = editor->Set(
                            Vans::MakeDocumentPropertyPath(Vans::DocumentPropertySpace::Scene, fieldPath), candidate,
                            [render = &renderAPI, entity = Vans::VansEditorSelectionService::Get().EntityGuid()](
                                const auto& snapshot, auto publication)
                            {
                                return render->PrepareSceneRenderResourceEdit(snapshot, std::move(publication), entity);
                            });
                        m_HasPreparedSceneEdit = !result.requiresStructuralProjection;
                        m_EntityEditError = result || result.requiresStructuralProjection ? std::string{} : result.message;
                        if (result.requiresStructuralProjection)
                        {
                            fieldValue = std::move(candidate);
                            changed = true;
                        }
                        else if (!result)
                            VANS_LOG_WARN("[Inspector] " << result.message);
                    }
                    continue;
                }

                changed |= DrawSerializedValue(
                    fieldName,
                    fieldValue,
                    pointer + "/data/" + EscapePointerToken(fieldName),
                    false,
                    type,
                    "data",
                    query);
            }
            if (type == "ModelRenderer" && MatchesPropertyLabel("Decal Sort Priority", query) &&
                Vans::ReadSerializedStringField(*data, "renderType", "opaque") == "decal")
            {
                if (Vans::FindObjectField(*data, "decalSortPriority"))
                {
                    if (ImGui::Button("Use decal material priority"))
                        changed |= Vans::EraseSerializedObjectField(*data, "decalSortPriority");
                }
                else if (ImGui::Button("Override decal sort priority"))
                {
                    Vans::SetSerializedObjectField(*data, "decalSortPriority", Vans::VansSerializedValue::Int(0));
                    changed = true;
                }
            }
            if (data->objectFields.empty()) ImGui::TextDisabled("No properties");
			if (type == "ActionHost")
			{
				const Vans::VansGameplayDiagnostics diagnostics =
					Vans::VansGameplayActionHostAuthoring::Validate(*data);
				for (const Vans::VansGameplayDiagnostic& diagnostic : diagnostics)
				{
					ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error),
						"%s", diagnostic.code.c_str());
					ImGui::SameLine();
					ImGui::TextWrapped("%s (%s)", diagnostic.message.c_str(),
						diagnostic.fieldPath.c_str());
				}
			}
			if (type == "LocalVolumetricFog")
				DrawLocalVolumetricFogDiagnostics(assetAPI, assetAuthoringAPI, *data);
			if (type == "SparseVolume")
				ImGui::TextWrapped(u8"选择 .svt 资产。关闭 playing 后拖动 timeSeconds 定位。nearMedia 使用低分辨率雾网格，关闭时逐像素步进。");
        }
        if (type == "Script" && changed)
            *authoredData = std::move(*scriptDisplayData);
        changed |= headerChanged;
        ImGui::Unindent(8.0f);
    }
    ImGui::PopID();
    return changed;
}

void VansInspectorWindow::Impl::DrawSceneSubObject(
	Vans::EditorAPI::IEngineEditorAPI& api)
{
	const Vans::EditorObjectHandle& handle =
		Vans::VansEditorSelectionService::Get().Snapshot().active;
	if (handle.domain != Vans::EditorObjectDomain::SceneSubObject)
		return;
	Vans::EditorAPI::SceneSkeletonNodePoseRequest request;
	request.entityGuid = handle.entityGuid;
	request.animationComponentGuid = handle.componentGuid;
	request.kind = handle.subObjectKind == Vans::SceneSubObjectKind::Socket
		? Vans::EditorAPI::SceneSkeletonNodeKind::Socket
		: Vans::EditorAPI::SceneSkeletonNodeKind::Bone;
	request.anchorGuid = handle.subObjectGuid;
	Vans::EditorAPI::IAnimationEditorAPI& animationAPI = api;
	const Vans::EditorAPI::SceneSkeletonNodePoseSnapshot pose =
		animationAPI.GetSceneSkeletonNodePose(request);
	if (!pose.available)
	{
		ImGui::TextWrapped(u8"选中的骨骼节点已不可用。");
		return;
	}

	const auto drawTransform = [](const char* id, const char* label,
		const Vans::EditorAPI::RuntimeTransformSnapshot& transform)
	{
		if (!VansEditorWidgets::SectionHeader(id, label, ImGuiTreeNodeFlags_DefaultOpen))
			return;
		if (!transform.available)
			ImGui::TextDisabled(u8"不可用");
		else
		{
			ImGui::TextWrapped(u8"位置  %.4f  %.4f  %.4f",
				transform.position.x, transform.position.y, transform.position.z);
			const auto& q = transform.rotation;
			const auto degrees = glm::degrees(glm::eulerAngles(glm::quat(q.w, q.x, q.y, q.z)));
			ImGui::TextWrapped(u8"旋转  %.3f  %.3f  %.3f", degrees.x, degrees.y, degrees.z);
			ImGui::TextWrapped(u8"缩放  %.4f  %.4f  %.4f",
				transform.scale.x, transform.scale.y, transform.scale.z);
		}
	};
	const auto drawIdentity = [](const char* label, const std::string& value)
	{
		ImGui::TextDisabled("%s", label);
		ImGui::TextWrapped("%s", value.c_str());
	};

	const bool isSocket = handle.subObjectKind == Vans::SceneSubObjectKind::Socket;
	VansEditorWidgets::ObjectHeading(pose.name.c_str(),
		isSocket ? u8"Socket（只读运行时姿态）" : u8"动画骨骼（只读姿态）");
	VansEditorWidgets::TaskSpacing();
	if (VansEditorWidgets::SectionHeader("Anchor Identity", u8"锚点标识", ImGuiTreeNodeFlags_DefaultOpen))
	{
		drawIdentity(u8"所属实体 GUID", pose.entityGuid);
		drawIdentity(u8"动画组件 GUID", pose.animationComponentGuid);
		drawIdentity(u8"骨架 GUID", pose.skeletonGuid);
		drawIdentity(isSocket ? "Socket GUID" : u8"骨骼 GUID", pose.anchorGuid);
		if (isSocket && !pose.boneGuid.empty())
			drawIdentity(u8"骨骼 GUID", pose.boneGuid);
		if (!pose.canonicalPath.empty())
			drawIdentity(u8"骨骼路径", pose.canonicalPath);
		drawIdentity(u8"姿态版本", std::to_string(pose.poseRevision));
	}
	if (isSocket)
		drawTransform("Socket Offset", u8"Socket 偏移", pose.localTransform);
	else
		drawTransform("Local Transform", u8"局部变换", pose.localTransform);
	drawTransform("Model Transform", u8"模型变换", pose.modelTransform);
	drawTransform("World Transform", u8"世界变换", pose.worldTransform);
}

void VansInspectorWindow::Impl::DrawSceneEntity(Vans::EditorAPI::IEngineEditorAPI& api)
{
	Vans::EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI = api;
	Vans::EditorAPI::IAssetEditorAPI& assetAPI = api;
	Vans::EditorAPI::IRuntimeSceneEditorAPI& runtimeSceneAPI = api;
	Vans::EditorAPI::ISceneInteractionEditorAPI& sceneInteractionAPI = api;
    Vans::VansSceneDocument* document = m_SceneDocuments.Document();
    Vans::VansSceneEditService* editor = m_SceneDocuments.EditService();
    if (!document || !editor) return;
    const std::string& selected = Vans::VansEditorSelectionService::Get().EntityGuid();
    if (m_EntityDocument != document || m_EntityGuid != selected)
    {
        m_EntityDocument = document;
        m_EntityGuid = selected;
        m_EntityEditError.clear();
        m_LodBuildMessage.clear();
        m_HasPreparedSceneEdit = false;
        m_Error.clear();
    }
    const auto sceneSnapshot = document->CreateSnapshot();
    if (m_EntityFeedbackState != sceneSnapshot.stateId)
    {
        m_EntityEditError.clear();
        m_HasPreparedSceneEdit = false;
        m_EntityFeedbackState = sceneSnapshot.stateId;
    }
    if (editor->IsPreparingEdit())
        m_HasPreparedSceneEdit = true;
    const Vans::VansSerializedValue& sceneRoot = sceneSnapshot.Root();
    const Vans::VansSerializedValue* entities = Vans::FindObjectField(sceneRoot, "entities");
    if (!entities || entities->kind != Vans::VansSerializedValue::Kind::Array)
    {
        ImGui::TextDisabled("Scene document has no entities");
        return;
    }

    for (std::size_t index = 0; index < entities->arrayItems.size(); ++index)
    {
        const Vans::VansSerializedValue& selectedEntity = entities->arrayItems[index];
        if (Vans::ReadSerializedStringField(selectedEntity, "id") != selected) continue;
        m_PendingObjectReferenceEdit.reset();
        Vans::VansSerializedValue editedEntity = m_SceneEntityDraft ? m_SceneEntityDraft->value : selectedEntity;
        const std::string pointer = "/entities/" + std::to_string(index);
        bool changed = false;
        bool structuralRuntimeRebuild = false;
        bool clothComponentEdited=false;

        char name[256]{};
        CopyToImGuiBuffer(name, sizeof(name),
            Vans::ReadSerializedStringField(editedEntity, "name", "Entity"));
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::PushFont(VansEditorTheme::Font(VansEditorFont::Heading));
        if (ImGui::InputText("##EntityName", name, sizeof(name)))
        {
            Vans::SetSerializedObjectField(
                editedEntity,
                "name",
                Vans::VansSerializedValue::String(name));
            changed = true;
        }
        ImGui::PopFont();
        ImGui::TextDisabled("Entity %s", selected.substr(0, 8).c_str());
        if (editor->IsPreparingEdit())
            ImGui::TextDisabled("Preparing render resources...");
        else
        {
            const auto& error = m_HasPreparedSceneEdit && !editor->PreparedEditError().empty()
                ? editor->PreparedEditError() : m_EntityEditError;
            if (!error.empty())
            {
                ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Error));
                ImGui::TextWrapped("%s", error.c_str());
                ImGui::PopStyleColor();
            }
        }
        const bool queryChanged = DrawPropertyFilter("##PropertyFilter", m_PropertySearch, m_FilteredPropertyStorage);
        const std::string propertyQuery = Lower(m_PropertySearch);

        VansEditorWidgets::VansScrollableBody properties("EntityProperties", ImGui::GetFrameHeightWithSpacing());
        if (queryChanged)
            ImGui::SetScrollY(0.0f);
        auto* propertyStorage = ImGui::GetStateStorage();
        if (!propertyQuery.empty())
            ImGui::SetStateStorage(&m_FilteredPropertyStorage);
        bool displayed = false;
        Vans::VansSerializedValue* editedComponents =
            Vans::FindObjectField(editedEntity, "components");
        if (editedComponents && editedComponents->kind == Vans::VansSerializedValue::Kind::Array)
        {
            const bool needsNavigationSchema = std::any_of(
                editedComponents->arrayItems.begin(), editedComponents->arrayItems.end(),
                [](const Vans::VansSerializedValue& component)
                {
                    return Vans::VansComponentTypeCatalog::HasTrait(
                        Vans::ReadSerializedStringField(component, "type"),
                        Vans::VansComponentTypeTrait::Navigation);
                });
            Vans::EditorAPI::INavigationEditorAPI& navigationAPI = api;
            m_NavigationSchema = needsNavigationSchema
                ? navigationAPI.GetNavigationAuthoringSchema()
                : Vans::EditorAPI::NavigationAuthoringSchema{};
            std::set<std::string> liveNavigationIds;
            for(const auto& component:editedComponents->arrayItems) liveNavigationIds.insert(Vans::ReadSerializedStringField(component,"id"));
            for(auto it=m_NavigationDrafts.begin();it!=m_NavigationDrafts.end();)
                if(!liveNavigationIds.count(it->first)) it=m_NavigationDrafts.erase(it); else ++it;
            for (std::size_t componentIndex = 0; componentIndex < editedComponents->arrayItems.size();)
            {
                bool remove = false;
                const bool componentChanged=DrawComponent(api, editedComponents->arrayItems[componentIndex],
                    pointer + "/components/" + std::to_string(componentIndex), propertyQuery, displayed, remove);
                changed|=componentChanged;
                const bool cloth=Vans::ReadSerializedStringField(editedComponents->arrayItems[componentIndex],"type")=="Cloth";
                clothComponentEdited|=cloth && (componentChanged || remove);
                if (componentChanged && Vans::ReadSerializedStringField(editedComponents->arrayItems[componentIndex], "type") == "HairPhysics")
                    structuralRuntimeRebuild = true;
                if(componentChanged && NavigationField(m_NavigationSchema,Vans::ReadSerializedStringField(editedComponents->arrayItems[componentIndex],"type"),"mapId"))
                    structuralRuntimeRebuild=true;
                if(componentChanged && Vans::ReadSerializedStringField(editedComponents->arrayItems[componentIndex],"type")=="NavigationSource")
                    structuralRuntimeRebuild=true;
                if (remove)
                {
                    editedComponents->arrayItems.erase(
                        editedComponents->arrayItems.begin() + componentIndex);
                    changed = true;
                    structuralRuntimeRebuild |= !cloth;
                }
                else ++componentIndex;
            }
			for (Vans::VansSerializedValue& component : editedComponents->arrayItems)
			{
				if (Vans::ReadSerializedStringField(component, "type") != "LODGroup") continue;
                if (!MatchesPropertyLabel("LODGroup", propertyQuery) &&
                    !MatchesPropertyLabel("Generate / Refresh LOD Assets", propertyQuery)) continue;
                displayed = true;
				if (ImGui::Button("Generate / Refresh LOD Assets", ImVec2(-1.0f, 0.0f)))
				{
					Vans::EditorAPI::ModelLodBuildRequest request;
					request.entityGuid = selected;
					const auto built = assetAuthoringAPI.BuildModelLods(request);
					m_LodBuildMessage = built.message;
					if (built.success)
					{
						using Value = Vans::VansSerializedValue;
						std::vector<Value> levels;
						for (std::size_t levelIndex = 0; levelIndex < built.levels.size(); ++levelIndex)
						{
							std::vector<Value> meshes;
							std::vector<Value> errors;
							for (const auto& part : built.levels[levelIndex].parts)
							{
								meshes.push_back(Value::String(part.model));
								// meshoptimizer 返回相对源包围球的误差；LOD 选择器消费
								// object-space 误差，因此在资源绑定时完成一次尺度换算。
								errors.push_back(Value::Float(part.error * built.centerRadius[3]));
							}
							levels.push_back(Value::Object({
								{ "meshes", Value::Array(std::move(meshes)) },
								{ "errors", Value::Array(std::move(errors)) },
								{ "screenHeight", Value::Float(levelIndex == 0 ? 0.2 : 0.05) }
							}));
						}
						Value* data = Vans::FindObjectField(component, "data");
						if (data)
						{
							Vans::SetSerializedObjectField(*data, "levels", Value::Array(std::move(levels)));
							changed = true;
							structuralRuntimeRebuild = true;
						}
					}
				}
                if (!m_LodBuildMessage.empty()) ImGui::TextWrapped("%s", m_LodBuildMessage.c_str());
			}
        }

        if (!propertyQuery.empty() && !displayed)
            ImGui::TextDisabled(u8"没有匹配的属性");
        ImGui::SetStateStorage(propertyStorage);
        properties.Close();
        if (ImGui::Button(u8"+ 添加组件###Add Component", ImVec2(-1.0f, 0.0f)))
        {
            m_AddComponentSearch.clear();
            ImGui::OpenPopup("AddComponent");
        }
        if (ImGui::IsPopupOpen("AddComponent"))
        {
            const ImVec2 buttonMin = ImGui::GetItemRectMin();
            const ImVec2 buttonMax = ImGui::GetItemRectMax();
            const auto& viewport = *ImGui::GetWindowViewport();
            const float spacing = ImGui::GetStyle().ItemSpacing.y;
            const float above = buttonMin.y - viewport.WorkPos.y - spacing;
            const float below = viewport.WorkPos.y + viewport.WorkSize.y - buttonMax.y - spacing;
            const float rowHeight = ImGui::GetFrameHeightWithSpacing();
            const float preferredHeight = rowHeight * 12.0f;
            const bool openAbove = above >= preferredHeight || above >= below;
            const float height = std::clamp(openAbove ? above : below, rowHeight * 3.0f, preferredHeight);
            const float width = std::min(buttonMax.x - buttonMin.x, rowHeight * 12.0f);
            ImGui::SetNextWindowPos(ImVec2(buttonMax.x, openAbove ? buttonMin.y - spacing : buttonMax.y + spacing),
                ImGuiCond_Always, ImVec2(1.0f, openAbove ? 1.0f : 0.0f));
            ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Always);
        }
        if (ImGui::BeginPopup("AddComponent"))
        {
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputTextWithHint("##ComponentFilter", u8"搜索组件…", &m_AddComponentSearch,
                ImGuiInputTextFlags_EscapeClearsAll);
            ImGui::BeginChild("ComponentChoices");
            const std::string componentQuery = Lower(m_AddComponentSearch);
            bool hasComponent = false;
            for (const Vans::VansComponentTypeDescriptor& descriptor : Vans::VansComponentTypeCatalog::All())
            {
				if (!descriptor.inspectorAddable)
					continue;
				const std::string type(descriptor.authoringType);
                if (!MatchesPropertyLabel(type, componentQuery)) continue;
                hasComponent = true;
				const bool singleton = descriptor.singleton;
                bool alreadyPresent = false;
                if (singleton)
                {
                    if (editedComponents && editedComponents->kind == Vans::VansSerializedValue::Kind::Array)
                    {
                        for (const Vans::VansSerializedValue& component : editedComponents->arrayItems)
                        {
                            if (Vans::ReadSerializedStringField(component, "type") == type)
                            {
                                alreadyPresent = true;
                                break;
                            }
                        }
                    }
                }
                if (alreadyPresent) ImGui::BeginDisabled();
                const bool selectedType = ImGui::Selectable(type.c_str());
                if (alreadyPresent) ImGui::EndDisabled();
                if (!selectedType || alreadyPresent) continue;
                if (!editedComponents || editedComponents->kind != Vans::VansSerializedValue::Kind::Array)
                {
                    Vans::SetSerializedObjectField(
                        editedEntity,
                        "components",
                        Vans::VansSerializedValue::Array({}));
                    editedComponents = Vans::FindObjectField(editedEntity, "components");
                }
                auto created=MakeSerializedComponent(type);
                if (type == "Vehicle")
                    Vans::SetSerializedObjectField(*Vans::FindObjectField(created, "data"), "bodyObject",
                        Vans::VansSerializedValue::String(Vans::ReadSerializedStringField(editedEntity, "name")));
                if (type == "ModelRenderer")
                {
                    const auto project = static_cast<Vans::EditorAPI::IProjectEditorAPI&>(api).GetProjectConfigSnapshot();
                    const auto cube = std::find_if(project.runtimeAssetBindings.begin(), project.runtimeAssetBindings.end(),
                        [](const auto& binding) { return binding.key == "cube"; });
                    const auto resolved = cube != project.runtimeAssetBindings.end() ? assetAPI.ResolveAssetGuid(cube->value) :
                        Vans::EditorAPI::AssetGuidResolution{};
                    if (!resolved.found || resolved.asset.type != Vans::EditorAPI::AssetType::Model)
                    {
                        m_EntityEditError = "ModelRenderer requires the project's cube model binding; configure it in Project Settings.";
                        continue;
                    }
                    const auto placement = runtimeSceneAPI.PrepareModelAssetPlacement({cube->value, {}});
                    const Vans::VansSerializedValue* defaults = nullptr;
                    if (placement.prepared && placement.sceneEntities.size() == 1)
                        if (const auto* components = Vans::FindObjectField(placement.sceneEntities.front(), "components"))
                            for (const auto& component : components->arrayItems)
                                if (Vans::ReadSerializedStringField(component, "type") == "ModelRenderer")
                                    defaults = Vans::FindObjectField(component, "data");
                    if (!defaults)
                    {
                        m_EntityEditError = placement.message.empty() ? "The cube binding must prepare one model entity." : placement.message;
                        continue;
                    }
                    *Vans::FindObjectField(created, "data") = *defaults;
                }
                if (type=="Cloth")
                {
                    Vans::EditorAPI::ClothAuthoringMesh mesh;
                    if (!api.GetClothAuthoringMesh(Vans::VansEditorSelectionService::Get().EntityGuid(),mesh,m_Error)) continue;
                    auto* data=Vans::FindObjectField(created,"data");
                    auto* binding=data?Vans::FindObjectField(*data,"meshBinding"):nullptr;
                    if (!binding) continue;
                    Vans::SetSerializedObjectField(*binding,"geometryFingerprint",Vans::VansSerializedValue::String(mesh.fingerprint));
                }
                if (editedComponents) editedComponents->arrayItems.push_back(std::move(created));
                changed = true;
                clothComponentEdited|=type=="Cloth";
                structuralRuntimeRebuild|=type!="Cloth";
                ImGui::CloseCurrentPopup();
            }
            if (!hasComponent)
                ImGui::TextDisabled(u8"没有匹配的组件");
            ImGui::EndChild();
            ImGui::EndPopup();
        }
        if (m_SceneEntityDraft && (ImGui::GetActiveID() != m_SceneEntityDraft->activeItem ||
            !ImGui::IsAnyItemActive() ||
            (m_SceneEntityDraft->textInput ? !ImGui::GetIO().WantTextInput : !ImGui::IsMouseDown(ImGuiMouseButton_Left)) ||
            !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))) changed = true;
        if (changed && Vans::SerializedValuesEqual(selectedEntity, editedEntity))
        {
            const auto restore = Vans::BuildRuntimeEntityPreviewChange(selectedEntity);
            if (m_SceneEntityDraft && !restore.Empty() && !sceneInteractionAPI.ApplyRuntimeEntityPreviewChange(restore))
                VansEditorWindow::ReloadCurrentSceneForEditing();
            m_SceneEntityDraft.reset();
            return;
        }
        if (changed)
        {
            structuralRuntimeRebuild |= Vans::RequiresRuntimeEntityRebuild(selectedEntity, editedEntity);
            if (!m_PendingObjectReferenceEdit && ImGui::IsAnyItemActive() &&
                (!m_SceneEntityDraft || m_SceneEntityDraft->activeItem == ImGui::GetActiveID()) &&
                (ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::GetIO().WantTextInput) &&
                ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
            {
                if (!m_SceneEntityDraft)
                    m_SceneEntityDraft = SceneEntityDraft{document, sceneSnapshot, selected, editedEntity,
                        ImGui::GetActiveID(), ImGui::GetIO().WantTextInput};
                else m_SceneEntityDraft->value = editedEntity;
                if (!structuralRuntimeRebuild)
                {
                    const auto preview = Vans::BuildRuntimeEntityPreviewChange(editedEntity);
                    if (preview.Empty() || !sceneInteractionAPI.ApplyRuntimeEntityPreviewChange(preview))
                    {
                        m_SceneEntityDraft.reset();
                        if (!sceneInteractionAPI.ApplyRuntimeEntityPreviewChange(Vans::BuildRuntimeEntityPreviewChange(selectedEntity)))
                            VansEditorWindow::ReloadCurrentSceneForEditing();
                        VANS_LOG_WARN("[Inspector] Property preview failed; restored the authoring value");
                    }
                }
                return;
            }
            m_SceneEntityDraft.reset();
            Vans::VansSceneEditPreparer prepare;
            if (structuralRuntimeRebuild)
                prepare = Vans::PrepareRuntimeEntityRebuild(static_cast<Vans::EditorAPI::IRenderEditorAPI&>(api),
                    runtimeSceneAPI, sceneInteractionAPI, *document, selected,
                    [] { VansEditorWindow::ReloadCurrentSceneForEditing(); });
            Vans::SceneEditResult result;
            if (m_PendingObjectReferenceEdit)
            {
                const Vans::ObjectReferenceAssignment edit = *m_PendingObjectReferenceEdit;
                result = editor->SetAndAssignObjectReference(
                    Vans::MakeDocumentPropertyPath(Vans::DocumentPropertySpace::Scene, pointer),
                    editedEntity, edit, std::move(prepare));
                m_PendingObjectReferenceEdit.reset();
            }
            else if (clothComponentEdited && !structuralRuntimeRebuild)
                result = Vans::CommitRuntimeEntityPreview(sceneInteractionAPI, *editor, *document, editedEntity);
            else
                result = editor->Set(
                    Vans::MakeDocumentPropertyPath(Vans::DocumentPropertySpace::Scene, pointer),
                    editedEntity, std::move(prepare));
            m_HasPreparedSceneEdit = result.preparing;
            m_EntityEditError = result ? std::string{} : result.message;
            if (!result)
            {
                VANS_LOG_WARN("[Inspector] " << result.message);
                if (!sceneInteractionAPI.ApplyRuntimeEntityPreviewChange(Vans::BuildRuntimeEntityPreviewChange(selectedEntity)))
                    VansEditorWindow::ReloadCurrentSceneForEditing();
            }
            else if (!result.preparing && !result.runtimeChangeApplied)
            {
                const auto previewChange = Vans::BuildRuntimeEntityPreviewChange(editedEntity);
                if (!previewChange.Empty() && !sceneInteractionAPI.ApplyRuntimeEntityPreviewChange(previewChange))
                    VansEditorWindow::ReloadCurrentSceneForEditing();
            }
        }
        return;
    }
    ImGui::TextDisabled("Selected entity no longer exists");
}

void VansInspectorWindow::Impl::DrawSceneSettings()
{
    Vans::VansSceneDocument* document = m_SceneDocuments.Document();
    Vans::VansSceneEditService* editor = m_SceneDocuments.EditService();
    if (!document || !editor) return;
    const auto sceneSnapshot = document->CreateSnapshot();
    const Vans::VansSerializedValue& sceneRoot = sceneSnapshot.Root();
    const Vans::VansSerializedValue* settingsValue = Vans::FindObjectField(sceneRoot, "settings");
    Vans::VansSerializedValue settings = settingsValue
        ? *settingsValue
        : Vans::VansSerializedValue::Object({});
    if (DrawSerializedValue("Scene Settings", settings, "/settings"))
    {
        const Vans::SceneEditResult result = editor->Set(
            Vans::MakeDocumentPropertyPath(Vans::DocumentPropertySpace::Scene, "/settings"),
            std::move(settings));
        if (!result) VANS_LOG_ERROR("[Inspector] " << result.message);
    }
}

bool VansInspectorWindow::Impl::LoadAssetDocuments(const std::filesystem::path& sourcePath)
{
    if (sourcePath != m_AssetPath)
    {
        m_AudioPreview->Stop();
        m_ParticleGraph.Close();
        m_AssetPropertySearch.clear();
        m_FilteredAssetPropertyStorage.Clear();
        m_RigCompilation.reset();
        m_SourceSaveErrorState.reset();
        m_ProfileValidation.reset();
    }
    m_AssetPath = sourcePath;
    m_TextureSourceWidth = 0;
    m_TextureSourceHeight = 0;
    if (Vans::VansAssetDatabase::Classify(sourcePath) == Vans::VansAssetType::Texture)
    {
        int channels = 0;
        std::string bytes;
        if (!Vans::VansReadAll(sourcePath, bytes, (std::numeric_limits<int>::max)()) && !bytes.empty())
            stbi_info_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),
                static_cast<int>(bytes.size()), &m_TextureSourceWidth, &m_TextureSourceHeight, &channels);
    }
    m_AssetDocuments = Vans::VansAssetDocumentRegistry::Get().GetOrOpen(sourcePath);
    m_Error = m_AssetDocuments ? m_AssetDocuments->lastError : "Cannot open asset document";
    return m_AssetDocuments &&
        (m_AssetDocuments->sourceDocument.IsLoaded() || m_AssetDocuments->metaDocument.IsLoaded());
}

bool VansInspectorWindow::Impl::SaveAssetDocuments(bool reloadSceneOnSuccess)
{
    m_Error.clear();
    m_SourceSaveErrorState.reset();
    if (!m_ActiveAPI)
    {
        m_Error = "Engine editor API is not available";
        return false;
    }

    const Vans::VansAssetSaveResult result =
        Vans::VansEditorAssetSaveService::Get().SaveAsset(*m_ActiveAPI, m_AssetDocuments);
    if (!result)
    {
        m_Error = result.message;
        const auto type = Vans::VansAssetDatabase::Classify(m_AssetPath);
        if (m_AssetDocuments && (type == Vans::VansAssetType::AnimationRig ||
            type == Vans::VansAssetType::AIBehavior ||
            !ProfileComponentType(type).empty() || type == Vans::VansAssetType::UILocalization ||
            type == Vans::VansAssetType::UIThemeTokens || type == Vans::VansAssetType::UIScreen ||
            type == Vans::VansAssetType::UIComponent || !AudioDocumentType(type).empty()))
            m_SourceSaveErrorState = m_AssetDocuments->sourceDocument.CurrentStateId();
        for (const std::string& error : result.errors)
            VANS_LOG_ERROR("[AssetSave] " << error);
        return false;
    }
    if (reloadSceneOnSuccess && result.wroteFile)
        VansEditorWindow::ReloadCurrentSceneForEditing();
    return true;
}

void VansInspectorWindow::Impl::DrawAudioAssetPreview(
    const std::filesystem::path& sourcePath,
    const Vans::VansSerializedValue& settings)
{
    const std::filesystem::path previewPath = NormalizePreviewPath(sourcePath);
    const Vans::EditorAPI::AudioPreviewSettings previewSettings = BuildAudioPreviewSettings(&settings);

    const bool sameAsset = !m_AudioPreview->CurrentPath().empty() &&
        NormalizePreviewPath(m_AudioPreview->CurrentPath()).wstring() == previewPath.wstring();
    const bool playing = sameAsset && m_AudioPreview->IsPlaying();

    VansGraphics::VansEditorWidgets::TaskSpacing();
    ImGui::TextUnformatted("Preview");
    ImGui::PushID("AudioAssetPreview");
    if (playing)
        ImGui::BeginDisabled();
    if (ImGui::Button("Play"))
    {
        std::string previewError;
        if (!m_AudioPreview->Play(previewPath, previewSettings, previewError))
            m_Error = previewError;
        else
            m_Error.clear();
    }
    if (playing)
        ImGui::EndDisabled();
    ImGui::SameLine();
    if (!playing)
        ImGui::BeginDisabled();
    if (ImGui::Button("Stop"))
        m_AudioPreview->Stop();
    if (!playing)
        ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", playing ? "Playing" : "Stopped");
    ImGui::TextDisabled(
        "%s  volume %.2f  pitch %.2f  bus %s%s",
        previewSettings.streaming ? "Streaming" : "Static",
        previewSettings.volume,
        previewSettings.pitch,
        previewSettings.bus.c_str(),
        previewSettings.spatial ? "  spatial" : "");
    ImGui::PopID();
}

void VansInspectorWindow::Impl::DrawRigCompilation(Vans::EditorAPI::IAnimationEditorAPI& api)
{
    auto& document = m_AssetDocuments->sourceDocument;
    const auto state = document.CurrentStateId();
    if (ImGui::Button(u8"编译动画 Rig###Compile Animation Rig", ImVec2(-1.0f, 0.0f)))
    {
        const auto root = Vans::EncodeSerializedValueJson<nlohmann::json>(document.SerializedRootSnapshot());
        m_RigCompilation.emplace(state, api.CompileAnimationRigDocument(root.dump()));
    }
    if (!m_RigCompilation)
        return;
    if (m_RigCompilation->first != state)
    {
        VansEditorWidgets::StatusLabel(u8"属性已变更，需重新编译", VansEditorColor::Warning);
        return;
    }
    const auto& compiled = m_RigCompilation->second;
    if (compiled.success)
    {
        VansEditorWidgets::StatusLabel(u8"骨架编译通过", VansEditorColor::Success);
        ImGui::TextWrapped("%s", compiled.skeletonName.c_str());
        ImGui::TextWrapped(u8"骨骼 %zu（虚拟 %zu）  IK 链 %zu  Socket %zu",
            compiled.bones, compiled.virtualBones, compiled.chains, compiled.sockets);
    }
    else
    {
        VansEditorWidgets::StatusLabel(u8"骨架编译失败", VansEditorColor::Error);
        if (compiled.message != m_Error)
            ImGui::TextWrapped("%s", compiled.message.c_str());
    }
}

void VansInspectorWindow::Impl::DrawProfileValidation(Vans::EditorAPI::IAnimationEditorAPI& animation,
    Vans::VansAssetType type, const Vans::VansSerializedValue& root)
{
    const auto state = m_AssetDocuments->sourceDocument.CurrentStateId();
    if (m_ProfileValidation && m_ProfileValidation->first != state)
        m_ProfileValidation.reset();
    if (ImGui::Button(u8"校验资源###Validate Profile", ImVec2(-1.0f, 0.0f)))
    {
        auto diagnostics = Vans::VansAssetDocumentTypeRegistry::Get().ValidateBeforeSave(type, m_AssetPath, root);
        if (type == Vans::VansAssetType::RetargetProfile && diagnostics.empty())
        {
            const auto* scene = m_SceneDocuments.Document();
            const auto snapshot = scene ? scene->CreateSnapshot() : Vans::SceneDocumentSnapshot{};
            const auto compiled = animation.CompileRetargetProfileDocument(
                m_AssetPath.u8string(), Vans::EncodeSerializedValueJson<nlohmann::json>(root).dump(),
                snapshot.HasRoot() ? &snapshot.Root() : nullptr, snapshot.sourcePath.u8string());
            std::string message = compiled.message;
            if (compiled.success)
                message = compiled.bindings > 0
                    ? u8"映射编译通过，已验证骨架组合 " + std::to_string(compiled.bindings)
                    : u8"资源字段校验通过，项目场景暂无绑定";
            diagnostics.push_back({compiled.success ? Vans::VansAssetDocumentDiagnosticSeverity::Info
                : Vans::VansAssetDocumentDiagnosticSeverity::Error, {}, std::move(message)});
        }
        m_ProfileValidation.emplace(state, std::move(diagnostics));
    }
    if (!m_ProfileValidation)
        return;
    if (m_ProfileValidation->second.empty())
        VansEditorWidgets::StatusLabel(u8"资源字段校验通过", VansEditorColor::Success);
    for (const auto& diagnostic : m_ProfileValidation->second)
    {
        if (diagnostic.severity == Vans::VansAssetDocumentDiagnosticSeverity::Info)
        {
            VansEditorWidgets::StatusLabel(diagnostic.message.c_str(), VansEditorColor::Success);
            continue;
        }
        const bool error = diagnostic.severity == Vans::VansAssetDocumentDiagnosticSeverity::Error;
        ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(
            error ? VansEditorColor::Error : VansEditorColor::Warning));
        ImGui::TextWrapped("%s", diagnostic.message.c_str());
        ImGui::PopStyleColor();
    }
}

void VansInspectorWindow::Impl::DrawAsset(Vans::EditorAPI::IEngineEditorAPI& api)
{
	Vans::EditorAPI::ISceneInteractionEditorAPI& sceneInteractionAPI = api;
    const std::filesystem::path selected = Vans::VansEditorSelectionService::Get().AssetPath();
	const Vans::VansAssetType selectedType = Vans::VansAssetDatabase::Classify(selected);
	const bool gameplayAuthoringAsset = Vans::VansGameplayAssetSchemaRegistry::IsGameplayAssetType(
		selectedType);
	const bool structuredAuthoringAsset =
		selectedType == Vans::VansAssetType::AnimatorController ||
		selectedType == Vans::VansAssetType::BoneMask ||
		selectedType == Vans::VansAssetType::Timeline ||
		gameplayAuthoringAsset;
    if (selected != m_AssetPath)
    {
        m_RenderPassParameterName.clear();
        LoadAssetDocuments(selected);
    }
    VansEditorWidgets::ObjectHeading(selected.filename().u8string().c_str(), selected.parent_path().u8string().c_str());
    const bool hasSource = !structuredAuthoringAsset && m_AssetDocuments && m_AssetDocuments->sourceDocument.IsLoaded();
    const bool hasMeta = m_AssetDocuments && m_AssetDocuments->metaDocument.IsLoaded();
    if (selectedType == Vans::VansAssetType::Unknown && !hasSource && !hasMeta)
    {
        std::error_code fileError;
        if (std::filesystem::is_regular_file(selected, fileError))
        {
            ImGui::TextDisabled("File");
            const auto bytes = std::filesystem::file_size(selected, fileError);
            if (!fileError) ImGui::Text("%llu bytes", static_cast<unsigned long long>(bytes));
            ImGui::TextWrapped("This file has no registered asset authoring schema.");
            return;
        }
    }
    const bool isRig = hasSource && selectedType == Vans::VansAssetType::AnimationRig;
    const std::string profileType(ProfileComponentType(selectedType));
    const bool uiScreen = selectedType == Vans::VansAssetType::UIScreen;
    const bool uiComponent = selectedType == Vans::VansAssetType::UIComponent;
    const auto audioType = AudioDocumentType(selectedType);
    const bool audioSnapshot = selectedType == Vans::VansAssetType::AudioBusSnapshot;
    const bool renderPass = selectedType == Vans::VansAssetType::RenderPass;
    const bool terrainAsset = selectedType == Vans::VansAssetType::Terrain;
    const std::string authoringType = isRig ? "AnimationRig" : renderPass ? "RenderPass" :
        terrainAsset ? "Terrain" : selectedType == Vans::VansAssetType::Material ? "Material" :
        selectedType == Vans::VansAssetType::Shader ? "Shader" :
        selectedType == Vans::VansAssetType::Particle ? "Particle" :
        uiScreen ? "UIScreen" : uiComponent ? "UIComponent" :
        audioType.empty() ? profileType : std::string(audioType);
    const bool queryChanged = (hasSource || hasMeta) && DrawPropertyFilter(
        "##AssetPropertyFilter", m_AssetPropertySearch, m_FilteredAssetPropertyStorage);
    const std::string propertyQuery = Lower(m_AssetPropertySearch);
    const bool canReimport = selectedType == Vans::VansAssetType::Texture &&
        m_ActiveAPI && !(m_AssetDocuments && m_AssetDocuments->IsDirty());
    const float rowHeight = ImGui::GetFrameHeightWithSpacing();
    VansEditorWidgets::VansScrollableBody properties("AssetProperties", rowHeight * (canReimport ? 2.0f : 1.0f));
    ImGui::PushID(selected.u8string().c_str());
    if (queryChanged)
        ImGui::SetScrollY(0.0f);
    auto* assetPropertyStorage = ImGui::GetStateStorage();
    if (!propertyQuery.empty())
        ImGui::SetStateStorage(&m_FilteredAssetPropertyStorage);
    bool hasMatchingProperty = false;
    if (m_AssetDocuments)
    {
        ImGui::TextDisabled("Source: %s  Meta: %s",
            m_AssetDocuments->sourceDocument.IsDirty() ? "Dirty" : "Clean",
            m_AssetDocuments->metaDocument.IsDirty() ? "Dirty" : "Clean");
    }
    VansGraphics::VansEditorWidgets::TaskSpacing();
	if (structuredAuthoringAsset)
	{
		const char* buttonLabel = selectedType == Vans::VansAssetType::AnimatorController
			? "Open Animation Graph Editor"
			: selectedType == Vans::VansAssetType::BoneMask ? "Open Bone Mask Editor"
			: selectedType == Vans::VansAssetType::Timeline
				? "Open Timeline Editor" : "Open GAF Editor";
		if (ImGui::Button(buttonLabel, ImVec2(-1.0f, 0.0f)))
			VansEditorWindow::OpenAssetForAuthoring(selected.string());
		ImGui::TextDisabled("This structured asset is edited through its validated authoring window.");
		VansGraphics::VansEditorWidgets::TaskSpacing();
	}

    if (uiScreen || uiComponent || selectedType == Vans::VansAssetType::UIXaml)
    {
        ImGui::BeginDisabled(m_AssetDocuments && m_AssetDocuments->IsDirty());
        if (ImGui::Button("Preview in UI Editor", ImVec2(-1.0f, 0.0f)))
            VansEditorWindow::OpenUIAssetPreview(selected);
        ImGui::EndDisabled();
    }

    if (hasSource)
    {
        if (m_SourceSaveErrorState &&
            *m_SourceSaveErrorState != m_AssetDocuments->sourceDocument.CurrentStateId())
        {
            m_SourceSaveErrorState.reset();
            m_AssetDocuments->lastError.clear();
            m_Error.clear();
        }
        if (isRig)
        {
            DrawRigCompilation(api);
            if (!m_Error.empty())
            {
                ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Error));
                ImGui::TextWrapped("%s", m_Error.c_str());
                ImGui::PopStyleColor();
            }
        }
        Vans::VansSerializedValue displayRootValue =
            m_AssetDocuments->sourceDocument.SerializedRootSnapshot();
        auto& document = m_AssetDocuments->sourceDocument;
        if (selectedType == Vans::VansAssetType::Shader)
        {
            if (m_ShaderDraftPath != selected || m_ShaderDraftBase != displayRootValue.stringValue)
            {
                m_ShaderDraftPath = selected;
                m_ShaderDraft = m_ShaderDraftBase = displayRootValue.stringValue;
            }
            ImGui::TextDisabled("GLSL");
            ImGui::InputTextMultiline("##ShaderSource", &m_ShaderDraft, ImVec2(-1.0f, 360.0f),
                ImGuiInputTextFlags_AllowTabInput);
            if (ImGui::IsItemDeactivatedAfterEdit() && m_ShaderDraft != displayRootValue.stringValue)
            {
                Vans::VansShaderAuthoringAsset parsed;
                // 无效草稿仍进入文档历史。保存和运行预览各自校验，失败不替换已发布程序。
                const auto edit = Vans::VansAssetDocumentEditService::ReplaceRoot(document,
                    Vans::VansSerializedValue::String(m_ShaderDraft), document.CurrentStateId());
                if (edit) Vans::ParseShaderSource(m_ShaderDraft, parsed, m_Error);
                else m_Error = edit.message;
            }
            hasMatchingProperty = true;
        }
        if (selectedType == Vans::VansAssetType::Material)
        {
            using Field = Vans::VansShaderFieldType;
            using Asset = Vans::EditorAPI::AssetType;
            using Value = Vans::VansSerializedValue;
            Vans::VansMaterialAuthoringAsset material;
            std::string reason;
            if (Vans::ReadMaterialAuthoringAsset(displayRootValue, material, reason))
            {
                const auto snapshot = api.GetShaderAuthoringSchema(material.ShaderGuid().ToString());
                const auto commit = [&](const auto& definition) {
                    if (!Vans::ValidateMaterialEdit(api, material, definition, m_Error)) return;
                    const auto result = Vans::VansAssetDocumentEditService::ReplaceRoot(document,
                        Vans::WriteMaterialAuthoringAssetRoot(material), document.CurrentStateId(),
                        Vans::PrepareMaterialAssetPreview(api));
                    m_Error = result.message;
                };
                const auto reference = [&](const std::string& label, Value& value, const std::string& path, Asset type) {
                    return DrawSerializedAssetReference(&api, label, value, path,
                        Vans::VansEditorPropertyDescriptorRegistry::ProjectAssetReferenceSlot(type), m_AssetReferenceSearch);
                };
                auto shader = material.shader;
                bool select = reference("Shader", shader, "/asset/shader", Asset::Shader);
                if (ImGui::BeginCombo(u8"内置表面", snapshot.definition ? snapshot.definition->surface.c_str() : ""))
                {
                    for (const auto& entry : Vans::VansBuiltInAssetCatalog::Entries())
                    {
                        if (entry.type != Vans::VansAssetType::Shader) continue;
                        const auto name = std::filesystem::path(entry.sourcePath).stem().u8string();
                        if (ImGui::Selectable(name.c_str(), material.ShaderGuid().ToString() == entry.guid))
                        {
                            shader = Value::Object({{"guid", Value::String(entry.guid)}});
                            select = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                if (m_PendingMaterial != material.guid) m_PendingShader.clear();
                if (select)
                {
                    m_PendingShader = Vans::ReadSerializedStringField(shader, "guid");
                    m_PendingMaterial = material.guid;
                }
                if (!m_PendingShader.empty())
                {
                    const auto target = api.GetShaderAuthoringSchema(m_PendingShader);
                    if (snapshot.definition && target.definition)
                    {
                        const auto dropped = Vans::ChangeMaterialShader(material, *snapshot.definition,
                            m_PendingShader, *target.definition);
                        if (!dropped.empty())
                        {
                            ImGui::TextWrapped(u8"切换到 %s 将移除以下覆盖值", m_PendingShader.c_str());
                            for (const auto& key : dropped) ImGui::BulletText("%s", key.c_str());
                        }
                        if (dropped.empty() || ImGui::Button(u8"移除并切换"))
                        {
                            commit(*target.definition);
                            m_PendingShader.clear();
                        }
                        else
                        {
                            ImGui::SameLine();
                            if (ImGui::Button(u8"取消切换")) m_PendingShader.clear();
                        }
                    }
                    else
                    {
                        m_Error = snapshot.definition ? target.message : snapshot.message;
                        m_PendingShader.clear();
                    }
                }
                else if (!snapshot.definition) m_Error = snapshot.message;
                else
                {
                    const auto& definition = *snapshot.definition;
                    if ((definition.surface == "Skin" || definition.surface == "Cloth" || definition.surface == "Subsurface") &&
                        ImGui::TreeNode(u8"普通受光目标预览"))
                    {
                        auto target = definition;
                        if (Vans::CompileOrdinaryLighting(target, reason))
                        {
                            ImGui::TextWrapped(u8"关闭专用受光模型时，以下字段不参与渲染。源材质保留这些值。");
                            for (const auto& field : target.inactiveFields)
                                ImGui::BulletText("%s", field.key.c_str());
                        }
                        else ImGui::TextWrapped("%s", reason.c_str());
                        ImGui::TreePop();
                    }
                    if (definition.surface == "Cloth" && ImGui::BeginCombo("Fabric preset", "Choose optical parameters"))
                    {
                        for (const auto& preset : Vans::GetClothMaterialPresets())
                            if (ImGui::Selectable(preset.name))
                            {
                                const auto optics = Vans::WriteClothMaterialParameters(preset.parameters);
                                for (const auto* key : {"roughness","specularWeight","sheenColor","sheenWeight",
                                    "sheenRoughness","anisotropy","diffuseTransmittance"})
                                    Vans::SetSerializedObjectField(material.parameters,key,*Vans::FindObjectField(optics,key));
                                commit(definition);
                            }
                        ImGui::EndCombo();
                    }
                    std::string lastGroup;
                    for (const auto& field : definition.fields)
                    {
                        if (!MatchesPropertyLabel(field.key,propertyQuery) && !MatchesPropertyLabel(field.label,propertyQuery))
                            continue;
                        if (field.group != lastGroup && !(lastGroup = field.group).empty())
                            ImGui::SeparatorText(lastGroup.c_str());
                        auto& values = field.IsTexture() ? material.textures : material.parameters;
                        const auto* stored = Vans::FindObjectField(values, field.key);
                        auto value = stored ? *stored : field.defaultValue;
                        ImGui::PushID(field.key.c_str());
                        const bool reset = stored && ImGui::SmallButton(u8"还原");
                        if (!stored) ImGui::TextDisabled(u8"继承");
                        ImGui::SameLine();
                        bool changed = false;
                        if (field.IsTexture() || field.type == Field::SkinProfile)
                        {
                            const auto blank = Value::Object({{"guid",Value::String("")}});
                            if (value.IsNull()) value = field.arraySize ?
                                Value::Array(std::vector<Value>(field.arraySize,blank)) : blank;
                            for (unsigned i = 0; i < std::max(1u,field.arraySize); ++i)
                            {
                                const auto suffix = field.arraySize ? "/" + std::to_string(i) : "";
                                auto& item = field.arraySize ? value.arrayItems.at(i) : value;
                                changed |= reference(field.label + suffix, item,
                                    (field.IsTexture() ? "/asset/textures/" : "/asset/parameters/") + field.key + suffix,
                                    field.IsTexture() ? Asset::Texture : Asset::SkinProfile);
                            }
                            if (changed && !field.arraySize && Vans::ReadSerializedStringField(value,"guid").empty())
                                value = Value::Null();
                        }
                        else if (field.type == Field::Bool)
                            changed = ImGui::Checkbox(field.label.c_str(), &value.boolValue);
                        else if (field.type == Field::Enum)
                        {
                            if (ImGui::BeginCombo(field.label.c_str(), value.stringValue.c_str()))
                            {
                                for (const auto& option : field.choices)
                                    if (ImGui::Selectable(option.c_str(),option == value.stringValue))
                                    { value = Value::String(option); changed = true; }
                                ImGui::EndCombo();
                            }
                        }
                        else if (field.type == Field::Int)
                        {
                            int number = static_cast<int>(value.intValue);
                            changed = field.minimum && field.maximum ?
                                ImGui::SliderInt(field.label.c_str(),&number,int(*field.minimum),int(*field.maximum)) :
                                ImGui::InputInt(field.label.c_str(),&number);
                            if (changed) value = Value::Int(number);
                        }
                        else
                        {
                            float v[4]{};
                            for (unsigned i = 0; i < field.width; ++i)
                                v[i] = static_cast<float>(Vans::ReadSerializedNumber(field.width == 1 ? value : value.arrayItems.at(i)));
                            if (field.type == Field::Color || field.type == Field::HDRColor)
                            {
                                const auto flags = field.type == Field::Color ? ImGuiColorEditFlags_None : ImGuiColorEditFlags_HDR;
                                changed = field.width == 3 ? ImGui::ColorEdit3(field.label.c_str(),v,flags) :
                                    ImGui::ColorEdit4(field.label.c_str(),v,flags);
                            }
                            else if (field.minimum && field.maximum)
                            {
                                const float lo = static_cast<float>(*field.minimum), hi = static_cast<float>(*field.maximum);
                                changed = ImGui::SliderScalarN(field.label.c_str(), ImGuiDataType_Float, v, field.width, &lo, &hi);
                            }
                            else changed = ImGui::DragScalarN(field.label.c_str(),ImGuiDataType_Float,v,field.width,0.01f);
                            if (changed)
                                for (unsigned i = 0; i < field.width; ++i)
                                    (field.width == 1 ? value : value.arrayItems.at(i)) = Value::Float(v[i]);
                        }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s  (line %u)",field.key.c_str(),field.line);
                        ImGui::PopID();
                        if (!changed && !reset) continue;
                        if (reset || value.IsNull()) Vans::EraseSerializedObjectField(values,field.key);
                        else
                        {
                            if (field.key == "skinProfile") Vans::EraseSerializedObjectField(values, "skinProfilePreset");
                            if (field.key == "skinProfilePreset") Vans::EraseSerializedObjectField(values, "skinProfile");
                            Vans::SetSerializedObjectField(values, field.key, std::move(value));
                        }
                        commit(definition);
                        break;
                    }
                }
            }
            else m_Error = reason;
            hasMatchingProperty = true;
            displayRootValue = Value::Object({});
        }
        if (!profileType.empty())
            DrawProfileValidation(api, selectedType, displayRootValue);
        if (displayRootValue.kind != Vans::VansSerializedValue::Kind::Object)
            displayRootValue = Vans::VansSerializedValue::Object({});
        if (renderPass)
            AddRenderPassDisplayFields(displayRootValue);
        std::optional<Vans::VansSerializedValue> storedReverbParameters;
        Vans::VansSerializedValue effectiveReverbParameters;
        if (selectedType == Vans::VansAssetType::AudioReverbPreset)
        {
            Vans::VansAudioReverbPresetAsset reverb;
            std::string error;
            if (Vans::ReadAudioReverbPresetAsset(displayRootValue, reverb, error))
            {
                using Value = Vans::VansSerializedValue;
                EnsureSerializedField(displayRootValue, "displayName", Value::String(reverb.displayName));
                effectiveReverbParameters = Vans::WriteAudioReverbPresetParameters(reverb.parameters);
                if (auto* parameters = Vans::FindObjectField(displayRootValue, "parameters"))
                {
                    storedReverbParameters = *parameters;
                    MergeSerializedDefaults(*parameters, effectiveReverbParameters);
                }
                else
                {
                    EnsureSerializedField(displayRootValue, "preset", Value::String("generic"));
                    MergeSerializedDefaults(displayRootValue, effectiveReverbParameters);
                }
            }
        }
        else if (IsAudioMixAsset(audioType))
            MergeAudioMixAuthoringDefaults(displayRootValue, audioType);
        if (selectedType == Vans::VansAssetType::RetargetProfile)
        {
            using Value = Vans::VansSerializedValue;
            EnsureSerializedField(displayRootValue, "boneMappings", Value::Array({}));
            EnsureSerializedField(displayRootValue, "controlBones", Value::Array({}));
            EnsureSerializedField(displayRootValue, "outputRotation",
                Value::Array({Value::Float(0), Value::Float(0), Value::Float(0), Value::Float(1)}));
        }
        const bool themeTokens = selectedType == Vans::VansAssetType::UIThemeTokens;
        const bool localization = selectedType == Vans::VansAssetType::UILocalization;
        if (themeTokens)
        {
            using Value = Vans::VansSerializedValue;
            EnsureSerializedField(displayRootValue, "name", Value::String("ThemeTokens"));
            for (const char* group : {"colors", "font", "spacing", "motion"})
                EnsureSerializedField(displayRootValue, group, Value::Object({}));
        }
        if (localization)
        {
            using Value = Vans::VansSerializedValue;
            EnsureSerializedField(displayRootValue, "locale", Value::String("default"));
            EnsureSerializedField(displayRootValue, "strings", Value::Object({}));
        }
        if (uiScreen || uiComponent)
        {
            using Value = Vans::VansSerializedValue;
            EnsureSerializedField(displayRootValue, "xaml", Value::Object({}));
            EnsureSerializedField(displayRootValue, "events", Value::Array({}));
            EnsureSerializedField(displayRootValue, "states", Value::Array({}));
            if (uiScreen)
            {
                for (const char* field : {"themes", "tokens", "localization", "dependencies"})
                    EnsureSerializedField(displayRootValue, field, Value::Array({}));
                EnsureSerializedField(displayRootValue, "inputPolicy", Value::Object({}));
                auto& input = *Vans::FindObjectField(displayRootValue, "inputPolicy");
                if (input.kind == Value::Kind::Object)
                    for (const char* field : {"mouse", "keyboard", "gamepad", "touch"})
                        EnsureSerializedField(input, field, Value::String("PassThrough"));
            }
            else
            {
                EnsureSerializedField(displayRootValue, "publicProperties", Value::Array({}));
                auto& properties = *Vans::FindObjectField(displayRootValue, "publicProperties");
                for (auto& property : properties.arrayItems)
                {
                    if (property.kind != Value::Kind::Object)
                        continue;
                    EnsureSerializedField(property, "binding", Value::String({}));
                    EnsureSerializedField(property, "default", Value::Null());
                }
            }
        }
        if (selectedType == Vans::VansAssetType::Shader &&
            ImGui::Button(u8"查看 Shader 日志", ImVec2(-1.0f, 0.0f)))
        {
            std::string programName = Vans::ReadSerializedStringField(displayRootValue, "name");
            if (programName.empty() && hasMeta)
                programName = Vans::ReadSerializedStringField(
                    m_AssetDocuments->metaDocument.SerializedRootSnapshot(), "guid");
            VansEditorWindow::OpenConsoleWithFilter(
                programName.empty() ? selected.filename().u8string() : std::move(programName));
        }
        if (selectedType == Vans::VansAssetType::Particle)
        {
            MergeParticleAuthoringSchema(displayRootValue, m_ParticleSchema);
            if (m_RequestParticleGraph)
            {
                m_RequestParticleGraph=false;
                m_ParticleGraph.Open();
            }
            auto& document=m_AssetDocuments->sourceDocument;
            const auto state=document.CurrentStateId();
            Vans::VansSerializedValue edited;
            if (m_ParticleGraph.Draw(api, m_ParticleSchema, displayRootValue, state,
                [&](const auto& key,auto& field,const auto& pointer,const auto& owner) {
                    return DrawSerializedValue(key,field,pointer,false,"Particle",owner,{});
                }, edited))
            {
                Vans::AssetDocumentEditResult result;
                if (m_PendingObjectReferenceEdit)
                {
                    // 保持 Inspector 既有的资源类型、GUID 及拖放事务验证。
                    result=Vans::VansAssetDocumentEditService::SetAndAssignObjectReference(
                        document,Vans::MakeInspectorDocumentPropertyPath("/asset/emitters"),
                        std::move(*Vans::FindObjectField(edited,"emitters")),*m_PendingObjectReferenceEdit,{});
                    m_PendingObjectReferenceEdit.reset();
                }
                else result=Vans::VansAssetDocumentEditService::ReplaceRoot(document,std::move(edited),state);
                m_Error=result.message;
                if (!result) VANS_LOG_ERROR("[ParticleGraph] " << result.message);
            }
        }
        const auto isUIResourceEntries = [themeTokens, localization](const std::string& key)
        {
            return (localization && key == "strings") ||
                (themeTokens && (key == "colors" || key == "font" || key == "spacing" || key == "motion"));
        };
        const auto matchesUIResourceEntries = [&](const std::string& key, const Vans::VansSerializedValue& value)
        {
            return MatchesPropertyLabel(key, propertyQuery) ||
                std::any_of(value.objectFields.begin(), value.objectFields.end(),
                    [&](const auto& entry) { return Lower(entry.first).find(propertyQuery) != std::string::npos; });
        };
        if (propertyQuery.empty() ||
            std::any_of(displayRootValue.objectFields.begin(), displayRootValue.objectFields.end(),
                [&](const auto& field)
                {
                    return isUIResourceEntries(field.first)
                        ? matchesUIResourceEntries(field.first, field.second)
                        : MatchesSerializedProperty(field.first, field.second, propertyQuery, audioSnapshot);
                }))
        {
            ImGui::SeparatorText(u8"资源属性");
            hasMatchingProperty = true;
        }
        for (auto& [propertyKey, propertyValue] : displayRootValue.objectFields)
        {
            if (selectedType == Vans::VansAssetType::Particle && propertyKey=="graph") continue;
            const std::string propertyPointer = "/asset/" + EscapePointerToken(propertyKey);
            const bool identity = propertyKey == "schemaVersion" || propertyKey == "guid" ||
                ((isRig || !profileType.empty() || !audioType.empty()) &&
                    (propertyKey == "assetKind" || propertyKey == "version"));
            using AssetType = Vans::EditorAPI::AssetType;
            AssetType referenceType = AssetType::Unknown;
            if (uiScreen)
            {
                if (propertyKey == "themes") referenceType = AssetType::UIXaml;
                else if (propertyKey == "tokens") referenceType = AssetType::UIThemeTokens;
                else if (propertyKey == "localization") referenceType = AssetType::UILocalization;
            }
            bool propertyEdited = false;
            if ((uiScreen || uiComponent) && propertyKey == "xaml")
            {
                if (!MatchesSerializedProperty(propertyKey, propertyValue, propertyQuery))
                    continue;
                propertyEdited = DrawSerializedAssetReference(&api, "XAML", propertyValue, propertyPointer,
                    Vans::VansEditorPropertyDescriptorRegistry::ProjectAssetReferenceSlot(AssetType::UIXaml),
                    m_AssetReferenceSearch);
            }
            else if (referenceType != AssetType::Unknown)
            {
                if (!MatchesSerializedProperty(propertyKey, propertyValue, propertyQuery))
                    continue;
                propertyEdited = DrawUIAssetReferences(&api, FriendlyLabel(propertyKey), propertyValue,
                    propertyPointer, referenceType, m_AssetReferenceSearch);
            }
            else if (isUIResourceEntries(propertyKey))
            {
                if (!matchesUIResourceEntries(propertyKey, propertyValue))
                    continue;
                const auto query = MatchesPropertyLabel(propertyKey, propertyQuery)
                    ? std::string_view{} : std::string_view(propertyQuery);
                const std::string caption = FriendlyLabel(propertyKey);
                propertyEdited = InspectorControls::DrawUIResourceEntries(caption.c_str(), propertyValue,
                    themeTokens, query, m_UIResourceKeyDraft);
            }
            else
            {
                propertyEdited = DrawSerializedValue(propertyKey, propertyValue, propertyPointer, identity,
                    authoringType, {}, propertyQuery);
            }

            if (propertyEdited)
            {
                Vans::VansSerializedValue editedProperty = propertyValue;
                if (storedReverbParameters && propertyKey == "parameters")
                {
                    // Keep untouched preset-derived fields sparse, so later preset edits still affect them.
                    for (const auto& [name, inherited] : effectiveReverbParameters.objectFields)
                    {
                        const auto* edited = Vans::FindObjectField(editedProperty, name);
                        if (!Vans::FindObjectField(*storedReverbParameters, name) &&
                            edited && Vans::SerializedValuesEqual(*edited, inherited))
                            Vans::EraseSerializedObjectField(editedProperty, name);
                    }
                }
                const Vans::VansPrepareAssetDocumentEdit prepare{};
                Vans::AssetDocumentEditResult result;
                if (selectedType==Vans::VansAssetType::Particle && propertyKey=="emitters" &&
                    !m_PendingObjectReferenceEdit && Vans::FindObjectField(displayRootValue,"graph"))
                {
                    auto& document=m_AssetDocuments->sourceDocument;
                    const auto state=document.CurrentStateId();
                    const auto before=document.SerializedRootSnapshot();
                    auto candidate=before;
                    Vans::SetSerializedObjectField(candidate,propertyKey,std::move(editedProperty));
                    if (ParticleGraphEdit::Prepare(candidate,m_Error))
                    {
                        ParticleGraphEdit::PruneRemovedNodes(before,candidate);
                        result=Vans::VansAssetDocumentEditService::ReplaceRoot(document,std::move(candidate),state);
                    }
                    else result.message=m_Error;
                }
                else if (renderPass)
                {
                    auto& document = m_AssetDocuments->sourceDocument;
                    const auto state = document.CurrentStateId();
                    auto root = document.SerializedRootSnapshot();
                    if (propertyKey == "source")
                        ApplyRenderPassSourceEdit(root, editedProperty);
                    if (propertyKey == "buffers" || propertyKey == "textures")
                    {
                        const auto* previous = Vans::FindObjectField(root, propertyKey);
                        const auto previousSize = previous ? previous->arrayItems.size() : 0;
                        if (editedProperty.arrayItems.size() > previousSize)
                            Vans::SetSerializedObjectField(editedProperty.arrayItems.back(),
                                "binding", RenderPassValue::Int(NextRenderPassBinding(root)));
                    }
                    if (propertyKey == "cameraWorldRect" && editedProperty.stringValue.empty())
                        Vans::EraseSerializedObjectField(root, propertyKey);
                    else
                        Vans::SetSerializedObjectField(root, propertyKey, std::move(editedProperty));
                    result = Vans::VansAssetDocumentEditService::ReplaceRoot(document, std::move(root), state);
                }
                else if (m_PendingObjectReferenceEdit)
                {
                    const Vans::ObjectReferenceAssignment edit = *m_PendingObjectReferenceEdit;
                    result = Vans::VansAssetDocumentEditService::SetAndAssignObjectReference(
                        m_AssetDocuments->sourceDocument,
                        Vans::MakeInspectorDocumentPropertyPath(propertyPointer),
                        std::move(editedProperty), edit, prepare);
                    m_PendingObjectReferenceEdit.reset();
                }
                else
                {
                    result = Vans::VansAssetDocumentEditService::Set(
                        m_AssetDocuments->sourceDocument,
                        Vans::MakeInspectorDocumentPropertyPath(propertyPointer),
                        std::move(editedProperty), prepare);
                }

                m_Error = result.message;
                if (!result)
                    VANS_LOG_ERROR("[Inspector] " << result.message);
                break;
            }
        }
    }
	else if (!structuredAuthoringAsset) ImGui::TextDisabled("Binary asset");

    if (hasMeta)
    {
        const Vans::VansSerializedValue metaRoot = m_AssetDocuments->metaDocument.SerializedRootSnapshot();
        const bool audioMeta = IsAudioMetaRoot(metaRoot);
        const auto* settingsValue = Vans::FindObjectField(metaRoot, "settings");
        if (settingsValue || audioMeta || selectedType == Vans::VansAssetType::Texture)
        {
            auto editedSettings = settingsValue ? *settingsValue : Vans::VansSerializedValue::Object({});
            if (audioMeta)
            {
                FillAudioImportDefaults(editedSettings);
                DrawAudioAssetPreview(selected, editedSettings);
            }
            bool usageChanged = false;
            std::string usageName;
            if (selectedType == Vans::VansAssetType::Texture)
            {
                using Value = Vans::VansSerializedValue;
                const Vans::VansTextureAssetImportSettings defaults;
                if (const auto* field = Vans::FindObjectField(editedSettings, "usage"))
                    usageName = field->stringValue;
                Vans::EraseSerializedObjectField(editedSettings, "usage");
                const bool showUsage = MatchesPropertyLabel("Texture Usage", propertyQuery) ||
                    MatchesPropertyLabel("Import Settings", propertyQuery);
                hasMatchingProperty |= showUsage;
                if (showUsage && ImGui::BeginCombo("Texture Usage", usageName.empty() ? "custom" : usageName.c_str()))
                {
                    if (ImGui::Selectable("custom", usageName.empty()) && !usageName.empty())
                    {
                        usageName.clear();
                        usageChanged = true;
                    }
                    for (const auto& preset : Vans::TextureUsages)
                        if (ImGui::Selectable(preset.name, usageName == preset.name) && usageName != preset.name)
                        {
                            usageName = preset.name;
                            usageChanged = true;
                        }
                    ImGui::EndCombo();
                }
                const auto* usage = Vans::FindTextureUsage(usageName);
                if (usageChanged)
                {
                    for (const auto* key : Vans::TextureUsageFields)
                        Vans::EraseSerializedObjectField(editedSettings, key);
                    if (usage)
                    {
                        Vans::SetSerializedObjectField(editedSettings, "useCompress", Value::Bool(usage->compressed));
                    }
                }
                if (!usage)
                {
                    EnsureSerializedField(editedSettings, "importChannel", Value::Int(defaults.channelCount));
                    EnsureSerializedField(editedSettings, "mipFilter", Value::String(defaults.mips.filter));
                    if (!Vans::FindObjectField(editedSettings, "sRGB"))
                        EnsureSerializedField(editedSettings, "colorSpace", Value::String("sRGB"));
                }
                else if (showUsage)
                    ImGui::TextDisabled("%s   %d channels   Mip: %s",
                        usage->linear ? "Linear" : "sRGB", usage->channels, usage->filter);
                EnsureSerializedField(editedSettings, "maxResidentDimension", Value::Int(defaults.maxResidentDimension));
                EnsureSerializedField(editedSettings, "needMip", Value::Bool(defaults.mipmapped));
                if (!usage) EnsureSerializedField(editedSettings, "precision", Value::String(defaults.precision));
                else Vans::EraseSerializedObjectField(editedSettings, "precision");
                if (usageName == "normalXYZ") Vans::EraseSerializedObjectField(editedSettings, "useCompress");
                else EnsureSerializedField(editedSettings, "useCompress", Value::Bool(usage ? usage->compressed : defaults.compressed));
            }
            const bool showImportSettings = MatchesSerializedProperty("Import Settings", editedSettings, propertyQuery);
            hasMatchingProperty |= showImportSettings;
            const bool edited = DrawSerializedValue("Import Settings", editedSettings, "/meta/settings",
                false, {}, {}, propertyQuery) || usageChanged;
            if (edited && !usageName.empty())
                Vans::SetSerializedObjectField(editedSettings, "usage", Vans::VansSerializedValue::String(usageName));
            if (showImportSettings && selectedType == Vans::VansAssetType::Texture &&
                m_TextureSourceWidth > 0 && m_TextureSourceHeight > 0)
            {
                const Vans::VansSerializedValue* capValue =
                    Vans::FindObjectField(editedSettings, "maxResidentDimension");
                if (capValue && capValue->kind == Vans::VansSerializedValue::Kind::Int &&
                    capValue->intValue >= 0 &&
                    capValue->intValue <= (std::numeric_limits<int>::max)())
                {
                    int residentWidth = m_TextureSourceWidth;
                    int residentHeight = m_TextureSourceHeight;
                    const std::uint32_t firstMip = Vans::SelectTextureResidentMip(
                        static_cast<std::uint32_t>(residentWidth),
                        static_cast<std::uint32_t>(residentHeight),
                        static_cast<std::uint32_t>(capValue->intValue));
                    for (std::uint32_t mip = 0; mip < firstMip; ++mip)
                    {
                        residentWidth = std::max(1, residentWidth / 2);
                        residentHeight = std::max(1, residentHeight / 2);
                    }
                    ImGui::TextDisabled("Source: %d x %d   GPU base: %d x %d",
                        m_TextureSourceWidth, m_TextureSourceHeight,
                        residentWidth, residentHeight);
                }
                else
                    ImGui::TextDisabled("Resident resolution limit is invalid");
            }
            if (edited)
            {
                if (selectedType == Vans::VansAssetType::Texture)
                {
                    const Vans::VansSerializedValue* capValue =
                        Vans::FindObjectField(editedSettings, "maxResidentDimension");
                    if (capValue && capValue->kind == Vans::VansSerializedValue::Kind::Int &&
                        capValue->intValue == 0)
                    {
                        auto& fields = editedSettings.objectFields;
                        fields.erase(std::remove_if(fields.begin(), fields.end(),
                            [](const auto& field) {
                                return field.first == "maxResidentDimension";
                            }), fields.end());
                    }
                }
                const Vans::AssetDocumentEditResult result =
                    Vans::VansAssetDocumentEditService::Set(
                        m_AssetDocuments->metaDocument,
                        Vans::MakeDocumentPropertyPath(Vans::DocumentPropertySpace::AssetMeta, "/settings"),
                        std::move(editedSettings));
                m_Error = result.message;
                if (!result)
                    VANS_LOG_ERROR("[Inspector] " << result.message);
            }
        }
        const bool showIdentity = MatchesPropertyLabel("Asset Identity", propertyQuery);
        const auto* guid = Vans::FindObjectField(metaRoot, "guid");
        const auto* importer = Vans::FindObjectField(metaRoot, "importer");
        const bool showGuid = guid && (showIdentity || MatchesPropertyLabel("GUID", propertyQuery));
        const bool showImporter = importer && (showIdentity || MatchesPropertyLabel("Importer", propertyQuery));
        hasMatchingProperty |= showGuid || showImporter;
        if (!propertyQuery.empty() && (showGuid || showImporter))
            ImGui::SetNextItemOpen(true, ImGuiCond_Once);
        if ((showGuid || showImporter) && ImGui::TreeNode("Asset Identity"))
        {
            if (showGuid)
            {
                Vans::VansSerializedValue displayGuid = *guid;
                DrawSerializedValue("GUID", displayGuid, "/meta/guid", true);
            }
            if (showImporter)
            {
                Vans::VansSerializedValue displayImporter = *importer;
                DrawSerializedValue("Importer", displayImporter, "/meta/importer", true);
            }
            ImGui::TreePop();
        }
    }
    if (!propertyQuery.empty() && !hasMatchingProperty)
        ImGui::TextDisabled(u8"没有匹配的属性");
    const auto& error = m_Error.empty() && m_AssetDocuments ? m_AssetDocuments->lastError : m_Error;
    if (!isRig && !error.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Error));
        ImGui::TextWrapped("%s", error.c_str());
        ImGui::PopStyleColor();
    }

    ImGui::SetStateStorage(assetPropertyStorage);
    ImGui::PopID();
    properties.Close();
    const bool dirty = m_AssetDocuments && m_AssetDocuments->IsDirty();
    if (canReimport && !dirty &&
        ImGui::Button("Reimport Streamed Texture", ImVec2(-1.0f, 0.0f)))
    {
        Vans::EditorAPI::IAssetAuthoringEditorAPI& assetAuthoring = *m_ActiveAPI;
        const auto result = assetAuthoring.ReimportStreamedTexture(selected.string());
        m_Error = result.success ? std::string{} : result.message;
    }
    if (!dirty) ImGui::BeginDisabled();
    if (ImGui::Button("Apply", ImVec2(-1.0f, 0.0f)))
        if (!SaveAssetDocuments()) VANS_LOG_ERROR("[Inspector] " << m_Error);
    if (!dirty) ImGui::EndDisabled();
}

void VansInspectorWindow::Impl::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& api)
{
	Vans::EditorAPI::ISceneInteractionEditorAPI& sceneInteractionAPI = api;
	Vans::EditorAPI::IParticleEditorAPI& particleAPI = api;
    m_AudioPreview->Tick();
    if (m_RequestParticleGraph)
    {
        ImGui::SetNextWindowCollapsed(false);
        ImGui::SetNextWindowFocus();
    }
    const bool contentVisible = ImGui::Begin("Inspector");
    m_ActiveAPI = &api;
    if (m_SceneEntityDraft)
    {
        const auto* document = m_SceneDocuments.Document();
        const auto current = document ? document->CreateSnapshot() : Vans::SceneDocumentSnapshot{};
        if (document != m_SceneEntityDraft->document || &current.Root() != &m_SceneEntityDraft->origin.Root() ||
            Vans::VansEditorSelectionService::Get().EntityGuid() != m_SceneEntityDraft->entityGuid ||
            ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
            api.GetPlayState() != Vans::EditorAPI::EnginePlayState::Edit)
        {
            if (document == m_SceneEntityDraft->document)
            {
                const auto restore = Vans::BuildRuntimeEntityPreviewChangeFromSceneRoot(current.Root(), m_SceneEntityDraft->entityGuid);
                if (!restore.Empty() && !sceneInteractionAPI.ApplyRuntimeEntityPreviewChange(restore))
                    VansEditorWindow::ReloadCurrentSceneForEditing();
            }
            m_SceneEntityDraft.reset();
        }
    }
    // 隐藏时仍允许已有拖拽草稿沿原路径提交或恢复，不构建闲置属性内容。
    if (contentVisible || m_SceneEntityDraft)
    {
    if (m_ParticleSchema.fields.empty()) m_ParticleSchema = particleAPI.GetParticleAuthoringSchema();
    m_CollisionLayerNames = sceneInteractionAPI.GetRuntimeCollisionLayerNames();
    const auto selectedNavigationEntity=Vans::VansEditorSelectionService::Get().EntityGuid();
    if(m_NavigationDraftEntity!=selectedNavigationEntity)
    { m_NavigationDrafts.clear(); m_NavigationDraftEntity=selectedNavigationEntity; }
    m_PendingObjectReferenceEdit.reset();
	const Vans::EditorObjectHandle& activeSelection =
		Vans::VansEditorSelectionService::Get().Snapshot().active;
    const bool canEditScene = api.GetPlayState() == Vans::EditorAPI::EnginePlayState::Edit;
    const auto* sceneEdits = m_SceneDocuments.EditService();
    const bool preparingSceneEdit = sceneEdits && sceneEdits->IsPreparingEdit();
    const bool sceneSelection = Vans::VansEditorSelectionService::Get().IsSceneSelected() ||
        !Vans::VansEditorSelectionService::Get().EntityGuid().empty();
    if (!canEditScene && sceneSelection)
    {
        ImGui::TextWrapped("Stop Play to edit the Scene document. These properties show authored values.");
        m_SceneEntityDraft.reset();
    }
    if (Vans::VansEditorSelectionService::Get().IsSceneSelected())
    {
        ImGui::BeginDisabled(!canEditScene || preparingSceneEdit); DrawSceneSettings(); ImGui::EndDisabled();
    }
	else if (activeSelection.domain == Vans::EditorObjectDomain::SceneSubObject)
		DrawSceneSubObject(api);
    else if (!Vans::VansEditorSelectionService::Get().EntityGuid().empty())
    {
        ImGui::BeginDisabled(!canEditScene || preparingSceneEdit); DrawSceneEntity(api); ImGui::EndDisabled();
    }
    else if (!Vans::VansEditorSelectionService::Get().AssetPath().empty()) DrawAsset(api);
    else ImGui::TextDisabled("Select an entity or project asset");
    }
    ImGui::End();
    m_ActiveAPI = nullptr;


}
}
