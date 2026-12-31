#include "VansParticleAsset.h"
#include "VansParticleProjectShader.h"
#include <algorithm>

namespace VansGraphics
{
std::vector<Vans::VansAssetGuid> VansParticleAsset::TextureDependencies() const
{
    std::vector<Vans::VansAssetGuid> result;
    const auto add = [&](VansParticleTextureSlot, const std::string& text) {
        Vans::VansAssetGuid guid;
        if (Vans::VansAssetGuid::TryParse(text,guid) && std::find(result.begin(),result.end(),guid)==result.end()) result.push_back(guid);
    };
    for (const auto& emitter : m_Emitters)
        if (emitter) for (const auto& output : emitter->m_Outputs) output.VisitTextures(add);
    return result;
}

std::vector<Vans::VansAssetGuid> VansParticleAsset::ShaderDependencies() const
{
    std::vector<Vans::VansAssetGuid> result;
    for (const auto& emitter : m_Emitters)
    {
        if (!emitter) continue;
        for (const auto& output : emitter->m_Outputs)
        {
            if (!output.m_Enabled || output.m_LightingMode!=VansParticleLightingMode::ProjectGLSL ||
                !output.m_ProjectShader) continue;
            for (const auto* text : {&output.m_ProjectShader->forwardGuid,&output.m_ProjectShader->captureGuid,&output.m_ProjectShader->pathTracingGuid})
            {
                Vans::VansAssetGuid guid;
                if (Vans::VansAssetGuid::TryParse(*text,guid) && std::find(result.begin(),result.end(),guid)==result.end())
                    result.push_back(guid);
            }
        }
    }
    return result;
}

std::vector<Vans::VansAssetGuid> VansParticleAsset::MeshDependencies() const
{
    std::vector<Vans::VansAssetGuid> result;
    for (const auto& emitter : m_Emitters)
    {
        if (!emitter) continue;
        for (const auto& output : emitter->m_Outputs)
        {
            if (!output.m_Enabled || output.m_Type!=VansParticleRendererType::Mesh) continue;
            Vans::VansAssetGuid guid;
            if (Vans::VansAssetGuid::TryParse(output.m_MeshGuid,guid) && std::find(result.begin(),result.end(),guid)==result.end())
                result.push_back(guid);
        }
    }
    return result;
}

std::vector<Vans::VansAssetGuid> VansParticleAsset::Dependencies() const
{
    auto result=TextureDependencies();
    const auto meshes=MeshDependencies();
    result.insert(result.end(),meshes.begin(),meshes.end());
    const auto shaders=ShaderDependencies();
    result.insert(result.end(),shaders.begin(),shaders.end());
    return result;
}
}
