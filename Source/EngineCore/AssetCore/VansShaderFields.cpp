#include "VansShaderAuthoringAsset.h"
#include "VansRenderPassAsset.h"
#include "VansAssetReference.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace Vans
{
namespace
{
using Kind = VansSerializedValue::Kind;
using Type = VansShaderFieldType;

bool NumberInRange(const VansShaderField& field, const VansSerializedValue& value)
{
    if (value.kind != Kind::Int && value.kind != Kind::Float) return false;
    const double x = value.kind == Kind::Int ? static_cast<double>(value.intValue) : value.floatValue;
    return std::isfinite(x) && std::abs(x) <= std::numeric_limits<float>::max() &&
        (!field.minimum || x >= *field.minimum) && (!field.maximum || x <= *field.maximum);
}

bool ValidElement(const VansShaderField& field, const VansSerializedValue& value)
{
    switch (field.type)
    {
    case Type::Texture2D:
    case Type::SkinProfile:
    {
        VansAssetGuid guid;
        return TryReadAssetGuidReference(value, guid);
    }
    case Type::Enum:
        return value.kind == Kind::String &&
            std::find(field.choices.begin(), field.choices.end(), value.stringValue) != field.choices.end();
    case Type::Bool:
        return value.kind == Kind::Bool;
    case Type::Int:
        return value.kind == Kind::Int && value.intValue >= INT32_MIN && value.intValue <= INT32_MAX &&
            NumberInRange(field, value);
    case Type::Float:
        return NumberInRange(field, value);
    default:
        return value.kind == Kind::Array && value.arrayItems.size() == field.width &&
            std::all_of(value.arrayItems.begin(), value.arrayItems.end(),
                [&](const auto& element) { return NumberInRange(field, element); });
    }
}
}

bool VansShaderField::Validate(const VansSerializedValue& value, std::string& error) const
{
    const auto failure = [&](std::string suffix, const std::string& reason)
    {
        error = "Shader line " + std::to_string(line) + ", field " + key + suffix + " expected " + reason;
        return false;
    };
    const auto element = [&](const auto& input, const std::string& suffix)
    {
        if (ValidElement(*this, input)) return true;
        if (IsTexture() || type == Type::SkinProfile) return failure(suffix, "one nonempty {guid} asset reference");
        if (type == Type::Bool) return failure(suffix, "bool");
        if (type == Type::Enum)
        {
            std::string options;
            for (const auto& item : choices) options += (options.empty() ? "" : ", ") + item;
            return failure(suffix, "one of " + options);
        }
        std::string expected = type == Type::Int ? "int32" : std::to_string(width) + " finite float component(s)";
        if (minimum) expected += " >= " + std::to_string(*minimum);
        if (maximum) expected += " <= " + std::to_string(*maximum);
        return failure(suffix, expected);
    };
    if (!arraySize) return element(value, "");
    if (value.kind != Kind::Array || value.arrayItems.size() != arraySize)
        return failure("", "array of length " + std::to_string(arraySize));
    for (std::size_t i = 0; i < arraySize; ++i)
        if (!element(value.arrayItems[i], "[" + std::to_string(i) + "]")) return false;
    return true;
}

bool VansShaderAuthoringAsset::BuildFieldLayout(std::string& error)
{
    std::uint64_t words = 0, textures = 0;
    std::unordered_set<std::string> semantics;
    for (auto& field : fields)
    {
        if (!field.semantic.empty() && field.IsTexture() && !semantics.insert(field.semantic).second)
        {
            error = "Duplicate texture semantic " + field.semantic + " at line " + std::to_string(field.line);
            return false;
        }
        const auto count = std::max(1u, field.arraySize);
        if (field.IsTexture())
        {
            field.offset = static_cast<std::uint32_t>(textures);
            field.stride = 1;
            textures += count;
        }
        else if (field.type != Type::SkinProfile)
        {
            const auto alignment = field.arraySize || field.width >= 3 ? 4u : field.width;
            words = (words + alignment - 1) / alignment * alignment;
            field.offset = static_cast<std::uint32_t>(words);
            field.stride = field.arraySize ? 4 : field.width;
            words += std::uint64_t(count) * field.stride;
        }
        if (words > 65536 || textures > 65536)
        { error = "Shader layout exceeds addressable field range at " + field.key; return false; }
    }
    if (const auto* stamp = FindProgram("SurfaceStamp"))
    {
        if (stamp->instanceLayout != "StampInstance" || stamp->kind != VansShaderProgramKind::Graphics ||
            fields.size() != 5 + VansStampTextureSemantics.size())
        { error = "SurfaceStamp requires StampInstance, five parameters and six texture fields"; return false; }
        const auto check = [&](const char* key, Type type, unsigned width)
        {
            const auto* field = FindField(key);
            if (field && !field->arraySize && field->type == type && field->width == width &&
                !field->defaultValue.IsNull() && (type != Type::Float || field->minimum.value_or(0) > 0)) return true;
            error = std::string("SurfaceStamp incompatible parameter ") + key;
            return false;
        };
        if (!check("stampUVRect", Type::Vec4, 4) || !check("tireShape", Type::Vec4, 4) ||
            !check("footTint", Type::Color, 4) || !check("tireTint", Type::Color, 3) ||
            !check("treadRepeatMeters", Type::Float, 1)) return false;
        const char* sampling[] = {"color", "normalTS", "height"};
        for (unsigned i = 0; i < VansStampTextureSemantics.size(); ++i)
        {
            const auto* key = VansStampTextureSemantics[i];
            const auto* field = FindField(key);
            if (!field || !field->IsTexture() || field->arraySize || field->semantic != key ||
                field->sampling != sampling[i % 3] || field->fallback != "required")
            { error = std::string("SurfaceStamp missing required ") + sampling[i % 3] + " texture " + key; return false; }
        }
    }
    parameterWords = static_cast<std::uint32_t>((words + 3u) & ~3ull);
    textureCount = static_cast<std::uint32_t>(textures);
    return true;
}

bool VansShaderField::CanTransferTo(const VansShaderField& destination) const
{
    return (key == destination.key || !semantic.empty()) && semantic == destination.semantic &&
        type == destination.type &&
        width == destination.width && arraySize == destination.arraySize && sampling == destination.sampling &&
        choices == destination.choices;
}

const VansShaderField* VansShaderAuthoringAsset::FindField(std::string_view key) const
{
    for (const auto& field : fields)
        if (field.key == key) return &field;
    return nullptr;
}

const VansShaderProgram* VansShaderAuthoringAsset::FindProgram(std::string_view usage) const
{
    for (const auto& entry : programs)
        if (entry.usage == usage) return &entry;
    return nullptr;
}
}
