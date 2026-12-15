#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace Vans
{
struct VansAssetRecord;

struct VansCookedAudio
{
    std::filesystem::path path;
    std::uint64_t hash = 0;
};

// Offline only. Preserve original containers when their semantics cannot be
// represented by a lossless PCM transcode.
bool CookLosslessWave(const VansAssetRecord& source, const std::filesystem::path& artifactRoot,
    bool allowCook, VansCookedAudio& result, std::string& error);
}
