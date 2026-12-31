#include "VansParticleProjectShader.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"

namespace VansGraphics
{
bool VansParticleProjectShader::Pack(const Vans::VansShaderAuthoringAsset& shader,
    VansParticleShaderSlots& slots, std::string& error) const
{
    using Type = Vans::VansShaderFieldType;
    if (parameters.kind != Vans::VansSerializedValue::Kind::Object || shader.parameterWords > 4 * slots.size())
    { error = "Particle inputs exceed the available push constant range"; return false; }
    for (const auto& [key, value] : parameters.objectFields)
    {
        const auto* field = shader.FindField(key);
        if (!field || field->IsTexture())
        { error = "Unknown particle parameter " + key; return false; }
    }
    VansParticleShaderSlots proposed;
    proposed.fill(glm::vec4(0));
    for (const auto& field : shader.fields)
    {
        if (field.IsTexture()) continue;
        if (field.arraySize || field.type == Type::Bool || field.type == Type::Int ||
            field.type == Type::SkinProfile || field.type == Type::Enum || field.offset + field.width > shader.parameterWords)
        { error = "Particle input requires a float or vector: " + field.key; return false; }
        const auto* value = Vans::FindObjectField(parameters, field.key);
        if (!value) value = &field.defaultValue;
        if (!field.Validate(*value, error)) return false;
        for (std::uint32_t i = 0; i < field.width; ++i)
        {
            const auto offset = field.offset + i;
            proposed[offset / 4][offset % 4] = static_cast<float>(Vans::ReadSerializedNumber(
                field.width == 1 ? *value : value->arrayItems[i]));
        }
    }
    slots = proposed;
    return true;
}
}
