#pragma once

#include <string>
#include <vector>

namespace Vans
{
    struct VansSceneShaderResourceRequest;
    class VansSceneResourceLoadContext;
}

namespace VansGraphics
{
    struct VansShaderEntry;
    class VansShaderManager;

    bool PrepareSceneShaderPrograms(const std::vector<Vans::VansSceneShaderResourceRequest>& requests,
        const Vans::VansSceneResourceLoadContext& loadContext, std::vector<VansShaderEntry>& output,
        std::string& error);

    bool ValidateRegisteredSceneShaderPrograms(const std::vector<VansShaderEntry>& programs,
        const VansShaderManager& registry, std::string& error,
        std::vector<VansShaderEntry>* replacements = nullptr);
}
