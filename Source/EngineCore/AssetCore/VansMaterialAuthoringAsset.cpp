#include "VansMaterialAuthoringAsset.h"
#include "VansShaderAuthoringAsset.h"
#include "VansAssetReference.h"
#include "Serialization/VansSerializedValueAccess.h"

#include <unordered_set>
#include <algorithm>

namespace Vans
{
namespace
{
using Value = VansSerializedValue;
using Kind = Value::Kind;

bool UniqueObject(const Value& object, const std::string& section, std::string& error)
{
    if (object.kind != Kind::Object)
    {
        error = section + " must be an object";
        return false;
    }
    std::unordered_set<std::string_view> seen;
    for (const auto& [key, item] : object.objectFields)
        if (key.empty() || !seen.insert(key).second)
        {
            error = section + " has an empty or repeated key '" + key + "'";
            return false;
        }
    return true;
}

bool ApplyValues(const VansShaderAuthoringAsset& definition, const Value& overrides,
    bool texture, bool authored, Value& result, std::string& error)
{
    if (!UniqueObject(overrides, texture ? "textures" : "parameters", error)) return false;
    for (const auto& [key, value] : overrides.objectFields)
    {
        const auto* field = definition.FindField(key);
        if (!field && authored)
        {
            const auto& omitted = definition.inactiveFields;
            const auto match = std::find_if(omitted.begin(), omitted.end(), [&](const auto& input) {
                return input.key == key && input.IsTexture() == texture;
            });
            if (match != omitted.end())
            {
                if (!match->Validate(value, error)) return false;
                continue;
            }
        }
        if (!field || texture != field->IsTexture())
        {
            error = std::string("Unknown material ") + (texture ? "texture " : "parameter ") + key;
            return false;
        }
        if (!field->Validate(value, error)) return false;
        SetSerializedObjectField(result, key, value);
    }
    return true;
}
}

VansAssetGuid VansMaterialAuthoringAsset::ShaderGuid() const
{
    VansAssetGuid guid;
    TryReadAssetGuidReference(shader, guid);
    return guid;
}

VansSerializedValue CreatePbrMaterialAuthoringParameters(
    float r, float g, float b, float metallic, float roughness, float ao)
{
    return Value::Object({
        {"albedo", Value::Array({Value::Float(r), Value::Float(g), Value::Float(b)})},
        {"metallic", Value::Float(metallic)},
        {"roughness", Value::Float(roughness)},
        {"ao", Value::Float(ao)}
    });
}

bool ReadMaterialAuthoringAsset(const Value& root, VansMaterialAuthoringAsset& asset, std::string& error)
{
    if (!UniqueObject(root, "Material", error)) return false;
    const auto* version = FindObjectField(root, "schemaVersion");
    if (!version || version->kind != Kind::Int || version->intValue != 2)
    { error = "Material requires schemaVersion 2"; return false; }
    VansMaterialAuthoringAsset parsed;
    for (const auto& [key, value] : root.objectFields)
    {
        if (key == "schemaVersion") continue;
        if (key == "guid" && value.kind == Kind::String) parsed.guid = value.stringValue;
        else if (key == "shader") parsed.shader = value;
        else if (key == "importSource" && value.kind == Kind::Object) parsed.importSource = value;
        else if (key == "parameters") parsed.parameters = value;
        else if (key == "textures") parsed.textures = value;
        else
        {
            error = "Unknown or invalid material property '" + key + "'";
            return false;
        }
    }
    VansAssetGuid guid;
    if (!VansAssetGuid::TryParse(parsed.guid, guid) || !parsed.ShaderGuid().IsValid())
    {
        error = "Material requires its own guid and exactly one shader {guid} reference";
        return false;
    }
    if (!UniqueObject(parsed.parameters, "parameters", error) || !UniqueObject(parsed.textures, "textures", error))
        return false;
    const auto reference = [&](const std::string& key, const Value& value)
    {
        if (TryReadAssetGuidReference(value, guid)) return true;
        error = "Material " + parsed.guid + " requires an exact {guid} reference for " + key;
        return false;
    };
    for (const auto& [key, value] : parsed.textures.objectFields)
    {
        if (value.kind == Kind::Array && !value.arrayItems.empty())
        {
            for (const auto& item : value.arrayItems) if (!reference(key, item)) return false;
        }
        else if (!reference(key, value)) return false;
    }
    if (const auto* profile = FindObjectField(parsed.parameters, "skinProfile"))
        if (!reference("skinProfile", *profile)) return false;
    asset = std::move(parsed);
    error.clear();
    return true;
}

VansSerializedValue WriteMaterialAuthoringAssetRoot(const VansMaterialAuthoringAsset& asset)
{
    auto root = Value::Object({{"schemaVersion", Value::Int(2)}, {"guid", Value::String(asset.guid)}, {"shader", asset.shader}});
    if (!asset.parameters.objectFields.empty()) SetSerializedObjectField(root, "parameters", asset.parameters);
    if (!asset.textures.objectFields.empty()) SetSerializedObjectField(root, "textures", asset.textures);
    if (!asset.importSource.IsNull()) SetSerializedObjectField(root, "importSource", asset.importSource);
    return root;
}

bool ResolveMaterialValues(const VansShaderAuthoringAsset& definition, const VansMaterialAuthoringAsset& asset,
    VansMaterialValues& values, std::string& error, const VansMaterialValues* session)
{
    if (definition.surface.empty() && !definition.FindProgram("SurfaceStamp") &&
        !definition.FindProgram("Transparent"))
    {
        error = "Shader has no material entry for " + asset.guid;
        return false;
    }
    VansMaterialValues candidate;
    for (const auto& field : definition.fields)
        if (!field.defaultValue.IsNull())
            (field.IsTexture() ? candidate.textures : candidate.parameters).objectFields.emplace_back(
                field.key, field.defaultValue);

    const auto apply = [&](const auto& source, bool authored)
    {
        return ApplyValues(definition, source.parameters, false, authored, candidate.parameters, error) &&
            ApplyValues(definition, source.textures, true, authored, candidate.textures, error);
    };
    if (!apply(asset, true) || (session && !apply(*session, false)))
    {
        error = "Material " + asset.guid + ", shader " + asset.ShaderGuid().ToString() + ": " + error;
        return false;
    }
    for (const auto& field : definition.fields)
    {
        if (field.fallback == "required" && !FindObjectField(candidate.textures, field.key))
        {
            error = "Material " + asset.guid + " requires texture " + field.key +
                " declared on Shader line " + std::to_string(field.line);
            return false;
        }
    }
    if (definition.surface == "Cloth" && ReadSerializedStringField(candidate.parameters, "alphaMode") == "mask" &&
        !FindObjectField(candidate.textures, "OpacityMap"))
    {
        error = "Masked Cloth requires an explicit linear opacity texture";
        return false;
    }
    if (const auto* strength = FindObjectField(candidate.parameters, "flowStrength");
        definition.surface == "Hair" && strength && ReadSerializedNumber(*strength) > 0 &&
        !FindObjectField(candidate.textures, "FlowMap"))
    {
        error = "Hair flowStrength requires a flow texture";
        return false;
    }
    if (FindObjectField(candidate.parameters, "skinProfile") && FindObjectField(asset.parameters, "skinProfilePreset"))
    {
        error = "Choose either skinProfile or skinProfilePreset";
        return false;
    }
    values = std::move(candidate);
    error.clear();
    return true;
}
}
