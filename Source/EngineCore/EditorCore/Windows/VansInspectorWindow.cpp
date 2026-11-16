#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "VansInspectorWindow.h"
#include "VansInspectorValueControls.h"

#include "../../AuthoringCore/VansAssetDocumentEditService.h"
#include "../../AuthoringCore/VansAssetDocumentRegistry.h"
#include "../VansEditorAssetSaveService.h"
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
#include "../../AssetCore/VansAssetGuid.h"
#include "../../AssetCore/VansAssetDatabase.h"
#include "../../AssetCore/VansTextureResidentMip.h"
#include "../../MaterialCore/VansClothMaterialParameters.h"
#include "../../AssetCore/VansMaterialAuthoringAsset.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../AssetCore/Serialization/VansSerializedObjectReference.h"
#include "../../GameplayActionSchema/VansGameplayAssetSchema.h"
#include "../../GameplayActionSchema/VansGameplayActionHostAuthoring.h"
#include "../../SceneCore/VansSceneDocument.h"
#include "../../SceneCore/VansSceneLocalVolumetricFogComponentConfig.h"
#include "../../SceneCore/VansSceneParentReference.h"
#include "../../SceneCore/VansComponentTypeCatalog.h"
#include "../../ScriptCore/VansLuaScriptInspectorService.h"
#include "../../Util/VansLog.h"

#include "imgui.h"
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
#include <unordered_map>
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

const std::vector<const char*>* EnumOptions(const std::string& key)
{
    static const std::vector<const char*> bodyType{ "static", "dynamic", "kinematic" };
    static const std::vector<const char*> colliderType{ "box", "sphere", "capsule", "mesh", "convex" };
    static const std::vector<const char*> renderType{ "opaque", "transparent", "decal" };
    static const std::vector<const char*> rayTracingMode{ "auto", "enabled", "disabled" };
    static const std::vector<const char*> materialType{
        "pbr", "pbr_emissive", "coat", "transparent", "pbr_transmission", "skin", "cloth", "hair", "subsurface", "grass", "emissive", "decal" };
    static const std::vector<const char*> colorSpace{ "sRGB", "linear" };
    static const std::vector<const char*> playMode{ "static", "streaming" };
    static const std::vector<const char*> attenuationMode{ "linear", "inverse", "exponential" };
    static const std::vector<const char*> audioBus{ "SFX", "Music", "UI", "Ambient", "Voice", "Master" };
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
    const std::string field = Lower(key);
    if (field == "bodytype") return &bodyType;
    if (field == "collidertype") return &colliderType;
    if (field == "rendertype") return &renderType;
    if (field == "raytracingmode") return &rayTracingMode;
    if (field == "materialtype") return &materialType;
    if (field == "colorspace") return &colorSpace;
    if (field == "playmode") return &playMode;
    if (field == "attenuationmode") return &attenuationMode;
    if (field == "bus" || field == "triggerbus" || field == "targetbus")
        return &audioBus;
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
    const std::string field = Lower(label);
    const std::string path = Lower(pointer);
    if (path.find("/asset/") != std::string::npos)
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
    if (field == "rules" || path.find("/rules") != std::string::npos)
    {
        return Value::Object({
            { "triggerBus", Value::String("Voice") },
            { "targetBus", Value::String("Music") },
            { "targetGain", Value::Float(0.35) },
            { "attackSeconds", Value::Float(0.08) },
            { "releaseSeconds", Value::Float(0.35) },
            { "enabled", Value::Bool(true) }
        });
    }
    if (field == "buses" || path.find("/buses") != std::string::npos)
    {
        return Value::Object({
            { "bus", Value::String("Music") },
            { "gain", Value::Float(1.0) }
        });
    }
    return std::nullopt;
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

void MergeParticleAuthoringSchema(Vans::VansSerializedValue& root,
    const Vans::EditorAPI::ParticleAuthoringSchemaSnapshot& schema)
{
    using Value = Vans::VansSerializedValue;
    if (const auto* asset = Vans::FindObjectField(schema.defaults, "asset")) MergeSerializedDefaults(root, *asset);
    const auto* defaultEmitter = Vans::FindObjectField(schema.defaults, "emitter");
    const auto* modules = Vans::FindObjectField(schema.defaults, "modules");
    auto* emitters = Vans::FindObjectField(root, "emitters");
    if (!defaultEmitter || !modules || !emitters || emitters->kind != Value::Kind::Array) return;
    for (auto& emitter : emitters->arrayItems)
    {
        MergeSerializedDefaults(emitter, *defaultEmitter);
        for (const char* phase : {"initialize", "update"})
        {
            auto* stack = Vans::FindObjectField(emitter, phase);
            if (!stack || stack->kind != Value::Kind::Array) continue;
            for (auto& module : stack->arrayItems)
                for (const auto& entry : modules->arrayItems)
                    if (Vans::ReadSerializedStringField(entry, "phase") == phase)
                        if (const auto* definition = Vans::FindObjectField(entry, "definition"))
                            if (Vans::ReadSerializedStringField(*definition, "module") == Vans::ReadSerializedStringField(module, "module"))
                                MergeSerializedDefaults(module, *definition);
        }
    }
}

bool DrawParticleModuleAddMenu(Vans::VansSerializedValue& stack,
    const std::string& pointer, const Vans::EditorAPI::ParticleAuthoringSchemaSnapshot& schema)
{
    using Value = Vans::VansSerializedValue;
    const std::string path = Lower(pointer);
    const auto hasSuffix = [&path](const char* suffix)
    {
        const std::size_t length = std::strlen(suffix);
        return path.size() >= length &&
            path.compare(path.size() - length, length, suffix) == 0;
    };
    const bool initialize = hasSuffix("/initialize");
    const bool update = hasSuffix("/update");
    if (path.find("/asset/emitters/") == std::string::npos ||
        (!initialize && !update) || stack.kind != Value::Kind::Array)
    {
        return false;
    }

    const auto* modules = Vans::FindObjectField(schema.defaults, "modules");
    if (!modules) return false;
    bool changed = false;
    if (ImGui::SmallButton("Add Module"))
        ImGui::OpenPopup("ParticleModuleMenu");
    if (ImGui::BeginPopup("ParticleModuleMenu"))
    {
        const auto drawOption = [&](const Value& definition)
        {
            const auto name = Vans::ReadSerializedStringField(definition, "module");
            const char* moduleName = name.c_str();
            const bool exists = std::any_of(stack.arrayItems.begin(), stack.arrayItems.end(),
                [moduleName](const Value& item)
                {
                    return item.kind == Value::Kind::Object &&
                        Vans::ReadSerializedStringField(item, "module") == moduleName;
                });
            if (exists)
                ImGui::BeginDisabled();
            if (ImGui::MenuItem(moduleName) && !exists)
            {
                stack.arrayItems.push_back(definition);
                changed = true;
            }
            if (exists)
                ImGui::EndDisabled();
        };
        for (const auto& entry : modules->arrayItems)
            if (Vans::ReadSerializedStringField(entry, "phase") == (initialize ? "initialize" : "update"))
                if (const auto* definition = Vans::FindObjectField(entry, "definition")) drawOption(*definition);
        ImGui::EndPopup();
    }
    return changed;
}

bool NormalizeAudioImportSettings(Vans::VansSerializedValue& settings)
{
    using Value = Vans::VansSerializedValue;
    bool changed = false;
    changed |= EnsureSerializedField(settings, "playMode", Value::String("static"));
    changed |= EnsureSerializedField(settings, "loop", Value::Bool(false));
    changed |= EnsureSerializedField(settings, "autoPlay", Value::Bool(false));
    changed |= EnsureSerializedField(settings, "volume", Value::Float(1.0));
    changed |= EnsureSerializedField(settings, "pitch", Value::Float(1.0));
    changed |= EnsureSerializedField(settings, "spatial", Value::Bool(false));
    changed |= EnsureSerializedField(settings, "referenceDistance", Value::Float(1.0));
    changed |= EnsureSerializedField(settings, "maxDistance", Value::Float(100.0));
    changed |= EnsureSerializedField(settings, "rolloff", Value::Float(1.0));
    changed |= EnsureSerializedField(settings, "attenuationMode", Value::String("linear"));
    changed |= EnsureSerializedField(settings, "reverbSend", Value::Float(0.0));
    changed |= EnsureSerializedField(settings, "bus", Value::String("SFX"));
    return changed;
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
                projectRoot.rootPath, scriptPath, entryName);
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
        for (const auto& [name, value] : result.fields)
            if (!name.empty() && !value.IsNull())
                Vans::SetSerializedObjectField(entry.fields, name, value);
        entry.descriptors = result.descriptors;
        found = fieldDefaultsCache.emplace(key, std::move(entry)).first;
    }

    if (descriptors)
        *descriptors = found->second.descriptors;

    bool changed = false;
    if (!scriptFields || scriptFields->kind != Vans::VansSerializedValue::Kind::Object)
        return changed;

    for (const auto& [fieldName, fieldValue] : found->second.fields.objectFields)
    {
        if (!Vans::FindObjectField(*scriptFields, fieldName))
        {
            Vans::SetSerializedObjectField(*scriptFields, fieldName, fieldValue);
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

bool RebuildRuntimeEntityFromSceneDocument(
    Vans::EditorAPI::IRuntimeSceneEditorAPI& runtimeSceneAPI,
    Vans::EditorAPI::ISceneInteractionEditorAPI& sceneInteractionAPI,
    const Vans::VansSceneDocument& document,
    const std::string& entityGuid,
    const char* logPrefix)
{
    if (entityGuid.empty())
        return false;

    const auto sceneSnapshot = document.CreateSnapshot();
    const Vans::VansSerializedValue& sceneRoot = sceneSnapshot.Root();
    const Vans::VansSerializedValue* entities = Vans::FindObjectField(sceneRoot, "entities");
    if (!entities || entities->kind != Vans::VansSerializedValue::Kind::Array)
        return false;

    const Vans::VansSerializedValue* entityToRebuild = nullptr;
    for (const Vans::VansSerializedValue& entity : entities->arrayItems)
    {
        const std::string id = Vans::ReadSerializedStringField(entity, "id");
        if (id == entityGuid)
            entityToRebuild = &entity;
    }
    if (!entityToRebuild)
        return false;

    Vans::EditorAPI::RuntimeEntityDestroyRequest destroyRequest;
    destroyRequest.entityGuid = entityGuid;
    if (!runtimeSceneAPI.DestroyRuntimeEntity(destroyRequest).destroyed)
    {
        VANS_LOG_WARN(logPrefix << " runtime destroy failed for entity '" << entityGuid << "'");
        return false;
    }

    Vans::EditorAPI::RuntimeSceneEntitiesCreateRequest createRequest;
    createRequest.sceneEntities.push_back(*entityToRebuild);
    const Vans::EditorAPI::RuntimeSceneEntitiesCreateResult createResult =
        runtimeSceneAPI.CreateRuntimeSceneEntities(createRequest);
    if (!createResult.created)
    {
        if (!createResult.message.empty())
            VANS_LOG_WARN(logPrefix << " runtime rebuild failed: " << createResult.message);
        return false;
    }

    return Vans::RestoreRuntimeChildHierarchy(sceneInteractionAPI, document, entityGuid);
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
		ImGui::TextDisabled("2D fields use Local XZ and are extruded along Local Y.");
	ImGui::TextDisabled("Configured upper bound: %d field texture fetches per volume/froxel hit.",
		configuredTextureFetches);
}

}

struct VansInspectorWindow::Impl
{
    void ShowWindow(Vans::EditorAPI::IEngineEditorAPI& api);
    void DrawSceneEntity(Vans::EditorAPI::IEngineEditorAPI& api);
	void DrawSceneSubObject(Vans::EditorAPI::IEngineEditorAPI& api);
    void DrawSceneSettings();
    void DrawAsset(Vans::EditorAPI::IEngineEditorAPI& api);
    void DrawAudioAssetPreview(const std::filesystem::path& sourcePath,
        const Vans::VansSerializedValue& metaRoot);
    bool DrawSerializedValue(const std::string& label, Vans::VansSerializedValue& value,
        const std::string& pointer, bool readOnly = false,
        const std::string& componentType = {}, const std::string& parentKey = {});
    bool DrawSerializedLuaScriptFields(Vans::VansSerializedValue& fields,
        const std::vector<Vans::LuaScriptFieldDescriptor>& descriptors,
        const std::string& pointer);
    bool DrawComponent(Vans::EditorAPI::IEngineEditorAPI& api, Vans::VansSerializedValue& component,
        const std::string& pointer, bool& removeRequested);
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
    bool m_ClothMaterialDocument = false;
    std::string m_Error;
    std::vector<std::string> m_CollisionLayerNames;
    std::unique_ptr<Vans::EditorAPI::IAudioPreviewSession> m_AudioPreview;
    Vans::EditorAPI::IEngineEditorAPI* m_ActiveAPI = nullptr;
    Vans::EditorAPI::ParticleAuthoringSchemaSnapshot m_ParticleSchema;
    Vans::EditorAPI::NavigationAuthoringSchema m_NavigationSchema;
    std::string m_NavigationActiveMap;
    struct NavigationDraft { Vans::VansSerializedValue original,edited; };
    std::map<std::string,NavigationDraft> m_NavigationDrafts;
    std::string m_NavigationDraftEntity;
    bool m_PendingVehicleRebuild = false;
    std::string m_PendingVehicleRebuildEntityGuid;
    std::optional<Vans::ObjectReferenceAssignment> m_PendingObjectReferenceEdit;
    struct SceneEntityDraft
    {
        const Vans::VansSceneDocument* document = nullptr;
        Vans::SceneDocumentSnapshot origin;
        std::string entityGuid;
        Vans::VansSerializedValue value;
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

VansInspectorWindow::VansInspectorWindow(Vans::EditorAPI::IAudioEditorAPI& audioAPI)
    : m_Impl(std::make_unique<Impl>())
{
    m_Impl->m_AudioPreview = audioAPI.CreateAudioPreviewSession();
}

VansInspectorWindow::~VansInspectorWindow() = default;

void VansInspectorWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& api)
{
    m_Impl->ShowWindow(api);
}

bool VansInspectorWindow::Impl::DrawSerializedLuaScriptFields(
    Vans::VansSerializedValue& fields,
    const std::vector<Vans::LuaScriptFieldDescriptor>& descriptors,
    const std::string& pointer)
{
    if (fields.kind != Vans::VansSerializedValue::Kind::Object)
        fields = Vans::VansSerializedValue::Object({});

    bool changed = false;
    std::vector<std::string> rendered;
    rendered.reserve(descriptors.size());
    for (const Vans::LuaScriptFieldDescriptor& descriptor : descriptors)
    {
        if (descriptor.name.empty())
            continue;

        Vans::VansSerializedValue* field = Vans::FindObjectField(fields, descriptor.name);
        if (!field && Vans::HasLuaScriptFieldDefault(descriptor))
        {
            Vans::SetSerializedObjectField(fields, descriptor.name, descriptor.defaultValue);
            field = Vans::FindObjectField(fields, descriptor.name);
            changed = true;
        }
        if (!field)
            continue;

        changed |= Vans::NormalizeLuaScriptFieldValue(*field, descriptor);
        rendered.push_back(descriptor.name);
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
                    objectReferenceSlot);
            }
            else
            {
                changed |= DrawSerializedEditorObjectReference(VansEditorWindow::GetSceneDocument(), m_PendingObjectReferenceEdit,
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
                "fields");
        }
    }

    for (auto& [fieldName, fieldValue] : fields.objectFields)
    {
        if (std::find(rendered.begin(), rendered.end(), fieldName) != rendered.end())
            continue;
        changed |= DrawSerializedValue(
            fieldName,
            fieldValue,
            pointer + "/" + EscapePointerToken(fieldName),
            false,
            "Script",
            "fields");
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
    ImGui::EndDisabled(); ImGui::SameLine(); ImGui::BeginDisabled(!dirty);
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
    const std::string& parentKey)
{
    ImGui::PushID(pointer.c_str());
    bool changed = false;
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
                    if(auto* document=VansEditorWindow::GetSceneDocument())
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
    if (!readOnly && m_ClothMaterialDocument && pointer.rfind("/asset/parameters/", 0) == 0)
    {
        if(label=="gpuSkinning" && value.kind==Vans::VansSerializedValue::Kind::Bool)
        {
            if(!ImGui::CollapsingHeader("Advanced cloth rendering"))return false;
            BeginProperty("GPU skin cache");
            changed=ImGui::Checkbox("##value",&value.boolValue);
            if(ImGui::IsItemHovered())ImGui::SetTooltip("Generate cloth vertices once on the GPU and reuse them in all render passes.");
            ImGui::PopID();return changed;
        }
        float minimum = 0.0f, maximum = 0.0f;
        if (Vans::GetClothMaterialScalarRange(label, minimum, maximum))
        {
            BeginProperty(label);
            float number = static_cast<float>(Vans::ReadSerializedNumber(value));
            changed = ImGui::SliderFloat("##value", &number, minimum, maximum, "%.3f");
            if (changed) value = Vans::VansSerializedValue::Float(number);
            ImGui::PopID();
            return changed;
        }
        if (label == "alphaMode" && value.kind == Vans::VansSerializedValue::Kind::String)
        {
            BeginProperty(label);
            int selection = value.stringValue == "mask" ? 1 : 0;
            const char* choices[]{"opaque", "mask"};
            changed = ImGui::Combo("##value", &selection, choices, 2);
            if (changed) value = Vans::VansSerializedValue::String(choices[selection]);
            ImGui::PopID();
            return changed;
        }
        if (label == "diffuseTransmittance" && IsSerializedNumericVector(value, 3, 3))
        {
            BeginProperty(label);
            float color[3];
            for (size_t i = 0; i < 3; ++i) color[i] = static_cast<float>(Vans::ReadSerializedNumber(value.arrayItems[i]));
            changed = ImGui::ColorEdit3("##value", color);
            if (changed) for (size_t i = 0; i < 3; ++i) value.arrayItems[i] = Vans::VansSerializedValue::Float(color[i]);
            ImGui::PopID();
            return changed;
        }
    }
    if (!readOnly && label == "data" && value.kind == Vans::VansSerializedValue::Kind::Object &&
        (componentType == "DirectionalLight" || componentType == "PointLight" || componentType == "SpotLight" || componentType == "RectLight") &&
        !Vans::FindObjectField(value, "cookie") && ImGui::Button("Add Cookie Settings"))
    {
        const auto defaults = Vans::VansComponentTypeCatalog::CreateDefaultData(componentType);
        if (const auto* cookie = Vans::FindObjectField(defaults, "cookie"))
        {
            value.objectFields.emplace_back("cookie", *cookie);
            changed = true;
        }
    }
    const Vans::EditorPropertyDescriptor propertyDescriptor =
        Vans::VansEditorPropertyDescriptorRegistry::Resolve(componentType, parentKey, label);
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
        const bool normalizedProjectAssetReference =
            Vans::NormalizeObjectReferenceSlotValue(value, *objectReferenceSlot);
        if (value.kind == Vans::VansSerializedValue::Kind::String)
        {
            const bool isEmptyOrKnownGuid = value.stringValue.empty() ||
				(m_ActiveAPI && static_cast<Vans::EditorAPI::IAssetEditorAPI&>(*m_ActiveAPI)
					.ResolveAssetGuid(value.stringValue).found);
            if (allowProjectAssetSlot ||
                (!value.stringValue.empty() && isEmptyOrKnownGuid))
            {
                ImGui::PopID();
                Vans::ObjectReferenceSlotDescriptor stringReferenceSlot = *objectReferenceSlot;
                stringReferenceSlot.storagePolicy = Vans::ObjectReferenceStoragePolicy::GuidString;
                const bool slotEdited = DrawSerializedAssetReference(m_ActiveAPI, label, value, pointer, stringReferenceSlot);
                return normalizedProjectAssetReference || slotEdited;
            }
        }
        else if (value.kind == Vans::VansSerializedValue::Kind::Object &&
            Vans::FindObjectField(value, "guid") != nullptr)
        {
            ImGui::PopID();
            const bool slotEdited = DrawSerializedAssetReference(m_ActiveAPI, label, value, pointer, *objectReferenceSlot);
            return normalizedProjectAssetReference || slotEdited;
        }
    }
    if (value.kind == Vans::VansSerializedValue::Kind::Object &&
        Vans::FindObjectField(value, "domain") != nullptr)
    {
        ImGui::PopID();
        return DrawSerializedEditorObjectReference(VansEditorWindow::GetSceneDocument(), m_PendingObjectReferenceEdit, label, value, pointer, objectReferenceSlot);
    }
    const std::string loweredParentKey = Lower(parentKey);
    if (value.kind == Vans::VansSerializedValue::Kind::Object &&
        loweredParentKey.find("parameters") != std::string::npos &&
        (Vans::FindObjectField(value, "value") || Vans::FindObjectField(value, "default")))
    {
        ImGui::PopID();
        return DrawSerializedMaterialParameter(label, value, readOnly);
    }

    switch (value.kind)
    {
    case Vans::VansSerializedValue::Kind::Object:
    {
        const ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_DefaultOpen |
            ImGuiTreeNodeFlags_SpanAvailWidth;
        if (ImGui::TreeNodeEx(FriendlyLabel(label).c_str(), flags))
        {
			const std::string semanticParent =
				Vans::ReadSerializedStringField(value, "module", label);
            for (auto& [fieldName, fieldValue] : value.objectFields)
            {
                const std::string childPointer = pointer + "/" + EscapePointerToken(fieldName);
                const bool identity = fieldName == "id" || fieldName == "guid" ||
                    fieldName == "sceneGuid" || fieldName == "schemaVersion" ||
                    fieldName == "version" || fieldName == "importer" ||
                    fieldName == "assetKind" ||
					(fieldName == "module" &&
						Lower(pointer).find("/asset/emitters/") != std::string::npos);
                changed |= DrawSerializedValue(
                    fieldName,
                    fieldValue,
                    childPointer,
                    readOnly || identity,
                    componentType,
                    semanticParent);
            }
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
        const bool numericVector = componentType != "Cloth" && !attachmentGuideReferences && value.arrayItems.size() >= 2 && value.arrayItems.size() <= 4 &&
            std::all_of(value.arrayItems.begin(), value.arrayItems.end(),
                [](const Vans::VansSerializedValue& item)
                {
                    return item.kind == Vans::VansSerializedValue::Kind::Int ||
                        item.kind == Vans::VansSerializedValue::Kind::Float;
                });
        if (numericVector)
        {
            std::array<float, 4> values{};
            for (std::size_t i = 0; i < value.arrayItems.size(); ++i)
                values[i] = static_cast<float>(Vans::ReadSerializedNumber(value.arrayItems[i]));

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
            else if (Lower(label) == "rotation" && value.arrayItems.size() == 4)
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
                if (componentType == "HairPhysics")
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
            componentType == "HairPhysics" ? ImGuiTreeNodeFlags_None : ImGuiTreeNodeFlags_DefaultOpen))
        {
            for (std::size_t index = 0; index < value.arrayItems.size();)
            {
                const std::string elementPointer = pointer + "/" + std::to_string(index);
                if (!readOnly)
                {
                    ImGui::PushID(elementPointer.c_str());
                    if(componentType=="Cloth" && label=="pins")
                    {
                        ImGui::BeginDisabled(index==0);
                        if(ImGui::SmallButton("Up")){std::swap(value.arrayItems[index],value.arrayItems[index-1]);changed=true;}
                        ImGui::EndDisabled();ImGui::SameLine();
                        ImGui::BeginDisabled(index+1==value.arrayItems.size());
                        if(ImGui::SmallButton("Down")){std::swap(value.arrayItems[index],value.arrayItems[index+1]);changed=true;}
                        ImGui::EndDisabled();ImGui::SameLine();
                    }
                    if (ImGui::SmallButton("Remove"))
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
                    "Element " + std::to_string(index),
                    value.arrayItems[index],
                    elementPointer,
                    readOnly,
                    componentType,
                    label);
                ++index;
            }
            if (!readOnly)
            {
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
				changed |= DrawParticleModuleAddMenu(value, pointer, m_ParticleSchema);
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
        else if (pointer == "/meta/settings/maxResidentDimension")
        {
            const std::int64_t step = 256;
            if (ImGui::InputScalar("##value", ImGuiDataType_S64, &edited, &step))
            {
                value = Vans::VansSerializedValue::Int(edited);
                changed = true;
            }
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
        else if (AudioControlAssetScalarLimits(label, pointer, minValue, maxValue, speed))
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
		else if (LocalVolumetricFogScalarLimits(label, componentType,
			minValue, maxValue, speed))
		{
			float numeric = static_cast<float>(edited);
			if (ImGui::DragFloat("##value", &numeric, speed, minValue, maxValue, "%.3f"))
			{
				value = Vans::VansSerializedValue::Float(std::clamp(numeric, minValue, maxValue));
				changed = true;
			}
		}
        else if (ParticleAssetScalarLimits(m_ParticleSchema, pointer,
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
        else if (componentType == "HairPhysics" || componentType == "Cloth")
        {
            // Compliance and fixed timestep need scientific precision; the
            // generic three-decimal drag would round useful values to zero.
            double precise = value.floatValue;
            if (ImGui::InputDouble("##value", &precise, 0.0, 0.0, "%.7g", ImGuiInputTextFlags_EnterReturnsTrue))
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
        else if (AudioControlAssetScalarLimits(label, pointer, minValue, maxValue, speed))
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
		else if (LocalVolumetricFogScalarLimits(label, componentType,
			minValue, maxValue, speed))
		{
			if (ImGui::DragFloat("##value", &edited, speed, minValue, maxValue, "%.3f"))
			{
				value = Vans::VansSerializedValue::Float(std::clamp(edited, minValue, maxValue));
				changed = true;
			}
		}
        else if (ParticleAssetScalarLimits(m_ParticleSchema, pointer,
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
            ImGui::TextDisabled("%s", current.c_str());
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
		else if (const auto* options = ParticleAssetEnumOptions(m_ParticleSchema, pointer))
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
		else if (const auto* options = EnumOptions(label))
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
    ImGui::SameLine();
    if (ImGui::Button("Reset Cloth")) api.SetClothPreview(entityGuid,status.preview,true,draft.error);
    ImGui::EndDisabled();
    ImGui::Text("Fixed ticks %u | Integration samples %u",status.steps,status.substeps);
    ImGui::Text("Native iterations %u | Dropped catch-up time %.4f s",status.nativeIterations,status.droppedSeconds);
    ImGui::Text("Contacts %u | Stretch %.4f",status.contacts,status.maximumStretchRatio);
    ImGui::Text("Presentation corrections %u | Maximum %.6f m",status.presentationCorrections,status.maximumPresentationCorrection);
    ImGui::SliderFloat("Simulation detail",&draft.simulationBake.triangleRatio,.05f,1.f,"%.2f");
    ImGui::InputFloat("Maximum surface error (m)",&draft.simulationBake.maximumErrorMeters,.001f,.005f,"%.4f");
    if(ImGui::Button("Bake Simulation Mesh"))
    {
        Value baked;
        if(api.BakeClothSimulationMesh(entityGuid,draft.edited,draft.simulationBake,baked,draft.error))draft.edited=std::move(baked);
    }
    ImGui::SameLine();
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
        if(ImGui::InputInt("Pin vertex",&draft.vertex) && selecting && draft.vertex>=0 &&
            static_cast<std::size_t>(draft.vertex)<draft.mesh.positions.size())selection.SelectClothVertex(std::uint32_t(draft.vertex));
        const bool vertexValid=draft.vertex>=0 && static_cast<std::size_t>(draft.vertex)<draft.mesh.positions.size();
        if (vertexValid)
        {
            const auto& p=draft.mesh.positions[draft.vertex];
            ImGui::TextDisabled("Model position: %.6f, %.6f, %.6f",p.x,p.y,p.z);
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
        ImGui::InputInt("Seam vertex A",&draft.seamA);ImGui::InputInt("Seam vertex B",&draft.seamB);
        ImGui::SameLine();
        if(ImGui::SmallButton("Use selected vertex for A"))draft.seamA=draft.vertex;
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
        if (ImGui::Button("Rebind current mesh and clear pins/seams"))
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
        ImGui::Text("Weather wind: %.2f m/s | X %.2f, Z %.2f",wind.speedMetersPerSecond,wind.directionX,wind.directionZ);
        if(ImGui::SmallButton("Open Scene weather settings"))Vans::VansEditorSelectionService::Get().SelectScene("ClothWeather");
    }
    for (auto& field:draft.edited.objectFields)
        DrawSerializedValue(field.first,field.second,pointer+"/"+field.first,false,"Cloth","data");
    bool applied=false;
    if (ImGui::Button("Apply Cloth Component") && api.ValidateClothData(entityGuid,draft.edited,draft.error))
    {
        data=draft.edited;applied=true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Discard Cloth Edits"))
    { draft.edited=data;draft.original=data;draft.error.clear(); }
    if (!draft.error.empty()) ImGui::TextWrapped("%s",draft.error.c_str());
    return applied;
}

bool VansInspectorWindow::Impl::DrawComponent(Vans::EditorAPI::IEngineEditorAPI& api,
    Vans::VansSerializedValue& component,
    const std::string& pointer, bool& removeRequested)
{
	Vans::EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI = api;
	Vans::EditorAPI::IAssetEditorAPI& assetAPI = api;
    if (component.kind != Vans::VansSerializedValue::Kind::Object)
        component = Vans::VansSerializedValue::Object({});

    const std::string type = Vans::ReadSerializedStringField(component, "type", "Component");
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
        if (type != "Transform" && ImGui::MenuItem("Remove Component")) removeRequested = true;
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

        std::vector<Vans::LuaScriptFieldDescriptor> scriptFieldDescriptors;
        if (type == "Script")
        {
            changed |= MergeLuaScriptFieldDefaults(
                *data,
                assetAuthoringAPI,
                &scriptFieldDescriptors);
        }

        if (data && data->kind == Vans::VansSerializedValue::Kind::Object)
        {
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
                ImGui::SameLine();
                if (ImGui::Button("Reset simulation"))
                    hairAPI.SetHairPhysicsPreview(entityGuid, status.preview, true, m_Error);
                ImGui::EndDisabled();
                ImGui::Text("Guides %u | Segments %u | Substeps %u | Contacts %u", status.guides, status.segments, status.steps, status.contacts);
                ImGui::Text("Additional scalp vertices %u | Additional guide points %u", status.attachedVertices, status.attachedPoints);
                ImGui::Text("Length ratio %.4f | Colliders %u | Dropped time %.4f s", status.maximumStretchRatio, status.colliders, status.droppedSeconds);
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
            if(navigation) changed|=DrawNavigationData(api,*data,type,Vans::ReadSerializedStringField(component,"id"),pointer);
            if (type == "ModelRenderer")
            {
                using Policy = Vans::VansTextureStreamingNode;
                auto* editor = VansEditorWindow::GetSceneEditService();
                const auto policy = Vans::ParseTextureStreamingNode(
                    Vans::ReadSerializedStringField(*data, "textureStreaming", "Inherit"));
                const bool preparing = editor && editor->IsPreparingEdit();
                ImGui::BeginDisabled(!editor || preparing || static_cast<bool>(m_SceneEntityDraft));
                if (ImGui::BeginCombo("Texture Streaming", policy ? Vans::TextureStreamingNodeName(*policy) : "Invalid"))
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
                            if (!result)
                                VANS_LOG_WARN("[Inspector] " << result.message);
                        }
                        if (selected)
                            ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
                ImGui::EndDisabled();
                if (preparing)
                    ImGui::TextDisabled("Preparing render resources...");
                else if (editor && !editor->PreparedEditError().empty())
                    ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error),
                        "%s", editor->PreparedEditError().c_str());
            }
            if(!navigation && type!="Cloth") for (auto& [fieldName, fieldValue] : data->objectFields)
            {
                if (type == "ModelRenderer" && fieldName == "textureStreaming")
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
                            pointer + "/data/fields");
                        ImGui::TreePop();
                    }
                    continue;
                }

                if (type == "ModelRenderer" &&
                    (fieldName == "materialOverrides" || fieldName == "submeshMaterialOverrides") &&
                    fieldValue.kind == Vans::VansSerializedValue::Kind::Object)
                {
                    auto* editor = VansEditorWindow::GetSceneEditService();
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
                        if (DrawSerializedAssetReference(&assetAPI, "Material 0", reference, fieldPath + "/default", materialSlot) &&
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
                                fieldPath + "/" + EscapePointerToken(slotName), materialSlot);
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
                    "data");
            }
            if (type == "ModelRenderer" &&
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
        }
        ImGui::Unindent(8.0f);
    }
    if (type == "Vehicle" && changed)
        m_PendingVehicleRebuild = true;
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
		ImGui::TextDisabled("The selected skeleton node is no longer available.");
		return;
	}

	auto drawTransform = [](const char* label,
		const Vans::EditorAPI::RuntimeTransformSnapshot& transform)
	{
		if (!ImGui::TreeNodeEx(label, ImGuiTreeNodeFlags_DefaultOpen))
			return;
		if (!transform.available)
			ImGui::TextDisabled("Unavailable");
		else
		{
			ImGui::Text("Position  %.4f  %.4f  %.4f",
				transform.position.x, transform.position.y, transform.position.z);
            const auto& q=transform.rotation;
            const auto degrees=glm::degrees(glm::eulerAngles(glm::quat(q.w,q.x,q.y,q.z)));
            ImGui::Text("Rotation  %.3f  %.3f  %.3f",degrees.x,degrees.y,degrees.z);
			ImGui::Text("Scale     %.4f  %.4f  %.4f",
				transform.scale.x, transform.scale.y, transform.scale.z);
		}
		ImGui::TreePop();
	};

	ImGui::TextUnformatted(pose.name.c_str());
	ImGui::TextDisabled(handle.subObjectKind == Vans::SceneSubObjectKind::Bone
		? "Animated Bone (read-only pose)" : "Rig Socket (read-only runtime pose)");
	VansGraphics::VansEditorWidgets::TaskSpacing();
	ImGui::Text("Owner Entity: %s", pose.entityGuid.c_str());
	ImGui::Text("Animation Component: %s", pose.animationComponentGuid.c_str());
	ImGui::Text("Skeleton: %s", pose.skeletonGuid.c_str());
	ImGui::Text("Pose Revision: %llu",
		static_cast<unsigned long long>(pose.poseRevision));
	ImGui::Text(handle.subObjectKind == Vans::SceneSubObjectKind::Bone
		? "Bone GUID: %s" : "Socket GUID: %s", pose.anchorGuid.c_str());
	if (!pose.boneGuid.empty() && handle.subObjectKind == Vans::SceneSubObjectKind::Socket)
		ImGui::Text("Bone GUID: %s", pose.boneGuid.c_str());
	if (!pose.canonicalPath.empty())
		ImGui::Text("Path: %s", pose.canonicalPath.c_str());
	drawTransform(handle.subObjectKind == Vans::SceneSubObjectKind::Socket
		? "Socket Offset" : "Local Transform", pose.localTransform);
	drawTransform("Model Transform", pose.modelTransform);
	drawTransform("World Transform", pose.worldTransform);
}

void VansInspectorWindow::Impl::DrawSceneEntity(Vans::EditorAPI::IEngineEditorAPI& api)
{
	Vans::EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI = api;
	Vans::EditorAPI::IRuntimeSceneEditorAPI& runtimeSceneAPI = api;
	Vans::EditorAPI::ISceneInteractionEditorAPI& sceneInteractionAPI = api;
    Vans::VansSceneDocument* document = VansEditorWindow::GetSceneDocument();
    Vans::VansSceneEditService* editor = VansEditorWindow::GetSceneEditService();
    if (!document || !editor) return;
    const std::string& selected = Vans::VansEditorSelectionService::Get().EntityGuid();
    const auto sceneSnapshot = document->CreateSnapshot();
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
        VansGraphics::VansEditorWidgets::TaskSpacing();

        VansEditorWidgets::VansScrollableBody properties("EntityProperties", ImGui::GetFrameHeightWithSpacing());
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
                    pointer + "/components/" + std::to_string(componentIndex), remove);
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
				if (ImGui::Button("Generate / Refresh LOD Assets", ImVec2(-1.0f, 0.0f)))
				{
					Vans::EditorAPI::ModelLodBuildRequest request;
					request.entityGuid = selected;
					const auto built = assetAuthoringAPI.BuildModelLods(request);
					static std::string lodBuildMessage;
					lodBuildMessage = built.message;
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
					if (!lodBuildMessage.empty()) ImGui::TextWrapped("%s", lodBuildMessage.c_str());
				}
			}
        }

        properties.Close();
        if (ImGui::Button("Add Component", ImVec2(-1.0f, 0.0f))) ImGui::OpenPopup("AddComponent");
        if (ImGui::BeginPopup("AddComponent"))
        {
            for (const Vans::VansComponentTypeDescriptor& descriptor : Vans::VansComponentTypeCatalog::All())
            {
				if (!descriptor.inspectorAddable)
					continue;
				const std::string type(descriptor.authoringType);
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
            ImGui::EndPopup();
        }
        if (m_SceneEntityDraft && (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || !ImGui::IsAnyItemActive() ||
            !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))) changed = true;
        if (changed)
        {
            const bool discreteStructureEdit = structuralRuntimeRebuild;
            if (!m_PendingVehicleRebuild)
                structuralRuntimeRebuild |= Vans::RequiresRuntimeEntityRebuild(selectedEntity, editedEntity);
            if (!discreteStructureEdit && !m_PendingObjectReferenceEdit && ImGui::IsAnyItemActive() &&
                ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::GetIO().WantTextInput &&
                ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
            {
                if (!m_SceneEntityDraft)
                    m_SceneEntityDraft = SceneEntityDraft{document, sceneSnapshot, selected, editedEntity};
                else m_SceneEntityDraft->value = editedEntity;
                if (!structuralRuntimeRebuild && !m_PendingVehicleRebuild)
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
            Vans::SceneEditResult result;
            if (m_PendingObjectReferenceEdit)
            {
                const Vans::ObjectReferenceAssignment edit = *m_PendingObjectReferenceEdit;
                result = editor->SetAndAssignObjectReference(
                    Vans::MakeDocumentPropertyPath(Vans::DocumentPropertySpace::Scene, pointer),
                    editedEntity,
                    edit);
                m_PendingObjectReferenceEdit.reset();
            }
            else if(clothComponentEdited && !structuralRuntimeRebuild)
                result=Vans::CommitRuntimeEntityPreview(sceneInteractionAPI,*editor,*document,editedEntity);
            else
            {
                result = editor->Set(
                    Vans::MakeDocumentPropertyPath(Vans::DocumentPropertySpace::Scene, pointer),
                    editedEntity);
            }
            if (!result)
            {
                VANS_LOG_ERROR("[Inspector] " << result.message);
                if (!sceneInteractionAPI.ApplyRuntimeEntityPreviewChange(Vans::BuildRuntimeEntityPreviewChange(selectedEntity)))
                    VansEditorWindow::ReloadCurrentSceneForEditing();
                m_PendingVehicleRebuild = false;
                m_PendingVehicleRebuildEntityGuid.clear();
            }
            else
            {
                if(!result.runtimeChangeApplied && structuralRuntimeRebuild)
                {
                    m_PendingVehicleRebuild = false;
                    m_PendingVehicleRebuildEntityGuid.clear();
                    if (!RebuildRuntimeEntityFromSceneDocument(
                        runtimeSceneAPI,
                        sceneInteractionAPI,
                        *document,
                        selected,
                        "[InspectorComponent]"))
                    {
                        VansEditorWindow::ReloadCurrentSceneForEditing();
                    }
                }
                else if(!result.runtimeChangeApplied)
                {
                    const Vans::EditorAPI::RuntimeEntityPreviewChange previewChange =
                        Vans::BuildRuntimeEntityPreviewChange(editedEntity);
                    if (!previewChange.Empty() &&
                        !sceneInteractionAPI.ApplyRuntimeEntityPreviewChange(previewChange))
                    {
                        VansEditorWindow::ReloadCurrentSceneForEditing();
                    }
                }
                if (m_PendingVehicleRebuild)
                    m_PendingVehicleRebuildEntityGuid = selected;
            }
        }
        return;
    }
    ImGui::TextDisabled("Selected entity no longer exists");
}

void VansInspectorWindow::Impl::DrawSceneSettings()
{
    Vans::VansSceneDocument* document = VansEditorWindow::GetSceneDocument();
    Vans::VansSceneEditService* editor = VansEditorWindow::GetSceneEditService();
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
        m_AudioPreview->Stop();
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
    const Vans::VansSerializedValue& metaRoot)
{
    if (!IsAudioMetaRoot(metaRoot))
        return;

    const std::filesystem::path previewPath = NormalizePreviewPath(sourcePath);
    const Vans::VansSerializedValue* settings = Vans::FindObjectField(metaRoot, "settings");
    const Vans::EditorAPI::AudioPreviewSettings previewSettings = BuildAudioPreviewSettings(settings);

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

void VansInspectorWindow::Impl::DrawAsset(Vans::EditorAPI::IEngineEditorAPI& api)
{
	Vans::EditorAPI::ISceneInteractionEditorAPI& sceneInteractionAPI = api;
    const std::filesystem::path selected = Vans::VansEditorSelectionService::Get().AssetPath();
	const std::string selectedExtension = Lower(selected.extension().string());
	const Vans::VansAssetType selectedType = Vans::VansAssetDatabase::Classify(selected);
	const bool gameplayAuthoringAsset = Vans::VansGameplayAssetSchemaRegistry::IsGameplayAssetType(
		selectedType);
	const bool structuredAuthoringAsset =
		selectedType == Vans::VansAssetType::AnimatorController ||
		selectedType == Vans::VansAssetType::BoneMask ||
		selectedType == Vans::VansAssetType::Timeline ||
		gameplayAuthoringAsset;
    if (selected != m_AssetPath) LoadAssetDocuments(selected);
    VansEditorWidgets::ObjectHeading(selected.filename().string().c_str(), selected.parent_path().string().c_str());
    VansEditorWidgets::VansScrollableBody properties("AssetProperties", ImGui::GetFrameHeightWithSpacing());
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

    if (!structuredAuthoringAsset && m_AssetDocuments && m_AssetDocuments->sourceDocument.IsLoaded())
    {
        Vans::VansSerializedValue displayRootValue =
            m_AssetDocuments->sourceDocument.SerializedRootSnapshot();
        if (displayRootValue.kind != Vans::VansSerializedValue::Kind::Object)
            displayRootValue = Vans::VansSerializedValue::Object({});
        Vans::MergeMaterialAuthoringSchema(api, displayRootValue);
        m_ClothMaterialDocument = selectedType == Vans::VansAssetType::Material &&
            Vans::ReadSerializedStringField(displayRootValue, "materialType") == "cloth";
        if (m_ClothMaterialDocument && ImGui::BeginCombo("Fabric preset", "Choose optical parameters"))
        {
            for (const auto& preset : Vans::GetClothMaterialPresets())
            {
                if (!ImGui::Selectable(preset.name)) continue;
                const auto* parameters = Vans::FindObjectField(displayRootValue, "parameters");
                Vans::VansClothMaterialParameters current;
                std::string error;
                if (!parameters || !Vans::ReadClothMaterialParameters(*parameters, current, error))
                {
                    VANS_LOG_ERROR("[Inspector] Invalid Cloth parameters: " << error);
                    continue;
                }
                auto replacement = preset.parameters;
                replacement.albedo = current.albedo;
                replacement.ao = current.ao;
                replacement.fiberRotationRadians = current.fiberRotationRadians;
                replacement.alphaMode = current.alphaMode;
                replacement.alphaCutoff = current.alphaCutoff;
                replacement.doubleSided = current.doubleSided;
                replacement.gpuSkinning = current.gpuSkinning;
                const auto encoded = Vans::WriteClothMaterialParameters(replacement);
                auto candidate = displayRootValue;
                Vans::SetSerializedObjectField(candidate, "parameters", encoded);
                Vans::VansSerializedValue sourceRoot;
                if (!Vans::PrepareClothMaterialAuthoringEdit(api, candidate, sourceRoot, error))
                {
                    m_Error = error;
                    VANS_LOG_ERROR("[Inspector] " << error);
                    continue;
                }
                const auto result = Vans::VansAssetDocumentEditService::Set(
                    m_AssetDocuments->sourceDocument,
                    Vans::MakeInspectorDocumentPropertyPath("/asset/parameters"), encoded);
                if (result)
                {
                    m_Error.clear();
                    Vans::SetSerializedObjectField(displayRootValue, "parameters", encoded);
                    sceneInteractionAPI.ApplyRuntimeMaterialPreviewChange(Vans::BuildRuntimeMaterialPreviewChange(
                        selected, m_AssetDocuments->sourceDocument.SerializedRootSnapshot(), "/asset/parameters"));
                }
                else VANS_LOG_ERROR("[Inspector] " << result.message);
            }
            ImGui::EndCombo();
        }
        if (selectedExtension == ".particle")
            MergeParticleAuthoringSchema(displayRootValue, m_ParticleSchema);
        for (auto& [propertyKey, propertyValue] : displayRootValue.objectFields)
        {
            const std::string propertyPointer = "/asset/" + EscapePointerToken(propertyKey);
            const bool identity = propertyKey == "schemaVersion" || propertyKey == "guid";
            if (DrawSerializedValue(propertyKey, propertyValue, propertyPointer, identity))
            {
                Vans::VansSerializedValue editedProperty = propertyValue;
                if (m_ClothMaterialDocument)
                {
                    Vans::VansSerializedValue candidateRoot;
                    std::string error;
                    if (!Vans::PrepareClothMaterialAuthoringEdit(api, displayRootValue, candidateRoot, error))
                    {
                        m_Error = error;
                        VANS_LOG_ERROR("[Inspector] " << error);
                        m_PendingObjectReferenceEdit.reset();
                        break;
                    }
                    if (const auto* property = Vans::FindObjectField(candidateRoot, propertyKey))
                        editedProperty = *property;
                }
                const auto prepare = selectedType == Vans::VansAssetType::Material
                    ? Vans::PrepareMaterialAssetPreview(static_cast<Vans::EditorAPI::IRenderEditorAPI&>(api))
                    : Vans::VansPrepareAssetDocumentEdit{};
                Vans::AssetDocumentEditResult result;
                if (m_PendingObjectReferenceEdit)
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
                if (result && !result.preparing)
                {
                    sceneInteractionAPI.ApplyRuntimeMaterialPreviewChange(
                        Vans::BuildRuntimeMaterialPreviewChange(
                            selected,
                            m_AssetDocuments->sourceDocument.SerializedRootSnapshot(),
                            propertyPointer));
                }
                break;
            }
        }
    }
	else if (!structuredAuthoringAsset) ImGui::TextDisabled("Binary asset");

    if (m_AssetDocuments && m_AssetDocuments->metaDocument.IsLoaded())
    {
        const Vans::VansSerializedValue metaRoot = m_AssetDocuments->metaDocument.SerializedRootSnapshot();
        const bool audioMeta = IsAudioMetaRoot(metaRoot);
        DrawAudioAssetPreview(selected, metaRoot);
        if (const Vans::VansSerializedValue* settingsValue = Vans::FindObjectField(metaRoot, "settings"))
        {
            Vans::VansSerializedValue editedSettings = *settingsValue;
            if (selectedType == Vans::VansAssetType::Texture)
                EnsureSerializedField(editedSettings, "maxResidentDimension",
                    Vans::VansSerializedValue::Int(0));
            const bool normalizedSettings =
                audioMeta ? NormalizeAudioImportSettings(editedSettings) : false;
            const bool edited = DrawSerializedValue(
                "Import Settings", editedSettings, "/meta/settings");
            if (selectedType == Vans::VansAssetType::Texture &&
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
            if (edited || normalizedSettings)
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
                if (!result)
                    VANS_LOG_ERROR("[Inspector] " << result.message);
            }
        }
        else if (audioMeta)
        {
            Vans::VansSerializedValue editedSettings = Vans::VansSerializedValue::Object({});
            NormalizeAudioImportSettings(editedSettings);
            const Vans::AssetDocumentEditResult result =
                Vans::VansAssetDocumentEditService::Set(
                    m_AssetDocuments->metaDocument,
                    Vans::MakeDocumentPropertyPath(Vans::DocumentPropertySpace::AssetMeta, "/settings"),
                    std::move(editedSettings));
            if (!result)
                VANS_LOG_ERROR("[Inspector] " << result.message);
        }
        if (ImGui::TreeNode("Asset Identity"))
        {
            if (const Vans::VansSerializedValue* guid = Vans::FindObjectField(metaRoot, "guid"))
            {
                Vans::VansSerializedValue displayGuid = *guid;
                DrawSerializedValue("GUID", displayGuid, "/meta/guid", true);
            }
            if (const Vans::VansSerializedValue* importer = Vans::FindObjectField(metaRoot, "importer"))
            {
                Vans::VansSerializedValue displayImporter = *importer;
                DrawSerializedValue("Importer", displayImporter, "/meta/importer", true);
            }
            ImGui::TreePop();
        }
    }
    const auto& error = m_Error.empty() && m_AssetDocuments ? m_AssetDocuments->lastError : m_Error;
    if (!error.empty()) ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error), "%s", error.c_str());

    properties.Close();
    const bool dirty = m_AssetDocuments && m_AssetDocuments->IsDirty();
    if (selectedType == Vans::VansAssetType::Texture && !dirty && m_ActiveAPI &&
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
	Vans::EditorAPI::IRuntimeSceneEditorAPI& runtimeSceneAPI = api;
	Vans::EditorAPI::ISceneInteractionEditorAPI& sceneInteractionAPI = api;
	Vans::EditorAPI::IParticleEditorAPI& particleAPI = api;
    m_AudioPreview->Tick();
    const bool contentVisible = ImGui::Begin("Inspector");
    m_ActiveAPI = &api;
    if (m_SceneEntityDraft)
    {
        const auto* document = VansEditorWindow::GetSceneDocument();
        const auto current = document ? document->CreateSnapshot() : Vans::SceneDocumentSnapshot{};
        if (document != m_SceneEntityDraft->document || &current.Root() != &m_SceneEntityDraft->origin.Root() ||
            Vans::VansEditorSelectionService::Get().EntityGuid() != m_SceneEntityDraft->entityGuid ||
            ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            if (document == m_SceneEntityDraft->document)
            {
                const auto restore = Vans::BuildRuntimeEntityPreviewChangeFromSceneRoot(current.Root(), m_SceneEntityDraft->entityGuid);
                if (!restore.Empty() && !sceneInteractionAPI.ApplyRuntimeEntityPreviewChange(restore))
                    VansEditorWindow::ReloadCurrentSceneForEditing();
            }
            m_SceneEntityDraft.reset();
            m_PendingVehicleRebuild = false;
            m_PendingVehicleRebuildEntityGuid.clear();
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
    if (Vans::VansEditorSelectionService::Get().IsSceneSelected()) DrawSceneSettings();
	else if (activeSelection.domain == Vans::EditorObjectDomain::SceneSubObject)
		DrawSceneSubObject(api);
    else if (!Vans::VansEditorSelectionService::Get().EntityGuid().empty()) DrawSceneEntity(api);
    else if (!Vans::VansEditorSelectionService::Get().AssetPath().empty()) DrawAsset(api);
    else ImGui::TextDisabled("Select an entity or project asset");
    }
    ImGui::End();
    m_ActiveAPI = nullptr;

    if (m_PendingVehicleRebuild && !m_SceneEntityDraft && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        m_PendingVehicleRebuild = false;
        const std::string entityGuid = m_PendingVehicleRebuildEntityGuid;
        m_PendingVehicleRebuildEntityGuid.clear();
        const Vans::VansSceneDocument* document = VansEditorWindow::GetSceneDocument();
        if (!document ||
            !RebuildRuntimeEntityFromSceneDocument(
                runtimeSceneAPI,
                sceneInteractionAPI,
                *document,
                entityGuid,
                "[InspectorVehicle]"))
        {
            VansEditorWindow::ReloadCurrentSceneForEditing();
        }
    }
}
}
