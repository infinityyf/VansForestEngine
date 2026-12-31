#include "VansEditorMaterialSchemaService.h"
#include "../AssetCore/VansTextureUsage.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../MaterialCore/VansClothMaterialParameters.h"
#include "../EngineAPILayer/Public/IAssetEditorAPI.h"

#include <algorithm>

namespace Vans
{
std::vector<std::string> ChangeMaterialShader(VansMaterialAuthoringAsset& material, const VansShaderAuthoringAsset& source,
    const std::string& guid, const VansShaderAuthoringAsset& destination)
{
    std::vector<std::string> dropped;
    const bool same = material.ShaderGuid().ToString() == guid;
    for (auto* values : {&material.parameters, &material.textures})
    {
        auto migrated = VansSerializedValue::Object({});
        for (const auto& [key, value] : values->objectFields)
        {
            const auto* from = source.FindField(key);
            const VansShaderField* match = nullptr;
            if (from && (same || !from->semantic.empty()))
            {
                for (const auto& target : destination.fields)
                {
                    if (same && target.key != key) continue;
                    if (!from->CanTransferTo(target)) continue;
                    if (match) { match = nullptr; break; }
                    match = &target;
                }
            }
            std::string reason;
            if (!match || !match->Validate(value, reason) || FindObjectField(migrated, match->key))
                dropped.push_back(key);
            else
                migrated.objectFields.emplace_back(match->key, value);
        }
        *values = std::move(migrated);
    }
    material.SetShader(guid);
    return dropped;
}

bool ValidateMaterialEdit(EditorAPI::IAssetEditorAPI& api, const VansMaterialAuthoringAsset& material,
    const VansShaderAuthoringAsset& shader, std::string& error)
{
    VansMaterialValues values;
    if (!ResolveMaterialValues(shader, material, values, error)) return false;
    for (const auto& field : shader.fields)
    {
        if (!field.IsTexture()) continue;
        const auto* value = FindObjectField(values.textures, field.key);
        if (!value) continue;
        for (std::uint32_t i = 0; i < std::max(field.arraySize, 1u); ++i)
        {
            const auto& ref = field.arraySize ? value->arrayItems[i] : *value;
            const auto guid = ReadSerializedStringField(ref, "guid");
            const auto resolved = api.ResolveAssetGuid(guid);
            const auto& texture = resolved.textureImport;
            const auto context = field.key + "[" + std::to_string(i) + "] " + guid + " ";
            if (!resolved.found || resolved.asset.type != EditorAPI::AssetType::Texture ||
                !texture.available || !TextureUsageMatchesField(texture.usage, field, texture.linear))
            {
                error = context + "expected " + field.sampling + ", got " + texture.usage;
                return false;
            }
            if (shader.surface == "Cloth" && IsClothTextureSlot(field.semantic) &&
                !ValidateClothTextureImport(field.semantic,
                    VansClothTextureImportSettings{texture.linear, texture.channelCount, texture.usage == "normal"}, error))
            {
                error = context + error;
                return false;
            }
        }
    }
    return true;
}
}
