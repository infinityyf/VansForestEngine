#pragma once

#include "../EngineCore/RenderCore/VansMaterial.h"
#include "../EngineCore/AssetCore/Storage/VansShaderAuthoringAssetStorage.h"
#include <stdexcept>

namespace ForestTests
{
std::string RegisterLitProgram(const std::string& usage);
void BindLitGBuffer(VansGraphics::VansMaterial& material);

inline std::filesystem::path SurfaceSource(const std::string& name)
{
    return std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() /
        "EngineAssets/Shaders/Surfaces" / (name + ".vshader");
}

inline std::shared_ptr<const Vans::VansShaderAuthoringAsset> SurfaceDefinition(const std::string& name)
{
    auto shader = std::make_shared<Vans::VansShaderAuthoringAsset>();
    std::string error;
    if (!Vans::VansShaderAuthoringAssetStorage::Load(SurfaceSource(name), *shader, error))
        throw std::runtime_error("Cannot load test surface " + name + ": " + error);
    return shader;
}

// 仅供无场景的单元测试。读取真实内置定义与默认值，GPU 场景走正式加载器。
inline void InitSurface(VansGraphics::VansMaterial& material, const std::string& name)
{
    using namespace VansGraphics;
    auto& config = material.m_Config;
    config.definition = SurfaceDefinition(name);
    std::string error;
    if (!Vans::ResolveMaterialValues(*config.definition, {}, config.values, error))
        throw std::runtime_error(error);
    if (name == "Lit") material.m_Lit = std::make_unique<VansLitInputs>(material);
    else if (name == "Grass") material.m_Grass = std::make_unique<VansGrassInputs>(material);
    else if (name == "Glass") material.m_Glass = std::make_unique<VansGlassInputs>(material);
    else if (name == "Cloth") material.m_Cloth = std::make_unique<VansClothInputs>(material);
}
}
