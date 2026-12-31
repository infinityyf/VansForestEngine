#pragma once

#include "Serialization/VansSerializedValue.h"
#include "VansAssetGuid.h"

namespace Vans
{
struct VansShaderAuthoringAsset;

struct VansMaterialValues
{
    VansSerializedValue parameters = VansSerializedValue::Object({});
    VansSerializedValue textures = VansSerializedValue::Object({});
};

struct VansMaterialAuthoringAsset
{
    std::string guid;
    VansSerializedValue importSource;
    VansSerializedValue shader;
    VansSerializedValue parameters = VansSerializedValue::Object({});
    VansSerializedValue textures = VansSerializedValue::Object({});

    VansAssetGuid ShaderGuid() const;
    void SetShader(const std::string& id)
    {
        shader = VansSerializedValue::Object({{"guid", VansSerializedValue::String(id)}});
    }
};

VansSerializedValue CreatePbrMaterialAuthoringParameters(
    float albedoR, float albedoG, float albedoB, float metallic, float roughness, float ao);

bool ReadMaterialAuthoringAsset(const VansSerializedValue& root,
    VansMaterialAuthoringAsset& asset, std::string& error);
VansSerializedValue WriteMaterialAuthoringAssetRoot(const VansMaterialAuthoringAsset& asset);

// 资产始终保存显式差异。解析后才生成当前使用点的只读数据。
bool ResolveMaterialValues(const VansShaderAuthoringAsset& definition,
    const VansMaterialAuthoringAsset& asset, VansMaterialValues& values, std::string& error,
    const VansMaterialValues* session = nullptr);
}
