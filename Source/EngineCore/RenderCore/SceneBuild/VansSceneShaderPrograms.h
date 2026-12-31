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
    struct VansShaderTargetCapabilities;
    struct VansSceneFeatures;
    bool ShaderUsageEnabled(const std::string& use, const VansSceneFeatures& features);
    class VansShaderManager;

    bool PrepareSceneShaderPrograms(const std::vector<Vans::VansSceneShaderResourceRequest>& requests,
        const Vans::VansSceneResourceLoadContext& loadContext, std::vector<VansShaderEntry>& output,
        std::string& error, const VansShaderTargetCapabilities* target = nullptr);

    bool ValidateRegisteredSceneShaderPrograms(const std::vector<VansShaderEntry>& programs,
        const VansShaderManager& registry, std::string& error,
        std::vector<VansShaderEntry>* replacements = nullptr);
}
