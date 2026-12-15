#pragma once

#include "VansTextureArtifact.h"
#include "../VansAssetMeta.h"
#include "../VansTextureImportSettings.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Vans
{
class VansReadFileLease;
struct VansFileFingerprint;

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
    // The same low8 encoder supplies offline artifacts and source-backed uploads.
    static bool EncodeSource(const std::string& bytes, const VansTextureAssetImportSettings& settings,
        VansCookedTextureData& result, std::string& error);

    static std::uint64_t InputKey(const std::filesystem::path& sourcePath,
        const VansTextureAssetImportSettings& settings, std::uint64_t sourceHash);
    static bool IsArtifactCurrent(const std::filesystem::path& artifactPath, std::uint64_t inputKey);

    static VansTextureCookResult CookIfNeeded(
        const std::filesystem::path& sourcePath,
        const VansAssetMeta& meta,
        const std::filesystem::path& artifactRoot,
        const VansFileFingerprint& source);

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

};
}
