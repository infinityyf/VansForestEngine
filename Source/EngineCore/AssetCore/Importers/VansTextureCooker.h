#pragma once

#include "VansTextureArtifact.h"
#include "../VansAssetMeta.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Vans
{
class VansReadFileLease;

struct VansCookedTextureData
{
    VansCookedTextureFormat format = VansCookedTextureFormat::Unknown;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<VansCookedTextureMip> mips;
    std::vector<std::uint8_t> data;
};

enum class VansTextureCookStatus
{
    NotEligible,
    UpToDate,
    Cooked,
    Failed
};

struct VansTextureCookResult
{
    VansTextureCookStatus status = VansTextureCookStatus::NotEligible;
    std::filesystem::path artifactPath;
    std::string error;
};

class VansTextureCooker
{
public:
    static VansTextureCookResult CookIfNeeded(
        const std::filesystem::path& sourcePath,
        const std::filesystem::path& metaPath,
        const VansAssetMeta& meta,
        const std::filesystem::path& artifactRoot);

    static bool LoadArtifact(
        const std::filesystem::path& artifactPath,
        VansCookedTextureData& result,
        std::string& error,
        std::uint32_t maxResidentDimension = 0);

    static bool LoadArtifact(
        const VansReadFileLease& file,
        const std::filesystem::path& artifactPath,
        VansCookedTextureData& result,
        std::string& error,
        std::uint32_t maxResidentDimension = 0);

private:
    static bool IsEligible(const std::filesystem::path& sourcePath, const VansAssetMeta& meta);
};
}
