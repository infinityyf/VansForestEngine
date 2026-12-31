#pragma once

#include "../VansShaderAuthoringAsset.h"

#include <filesystem>
#include <string>

namespace Vans
{
class VansShaderAuthoringAssetStorage
{
public:
    static std::string EncodeLayout(const VansShaderAuthoringAsset& shader, bool forReload = false);
    static bool LoadLayout(const std::filesystem::path& path, VansShaderAuthoringAsset& shader, std::string& error);
    static bool Load(
        const std::filesystem::path& path,
        VansShaderAuthoringAsset& asset,
        std::string& error);
};
}
