#pragma once

#include "../VansAssetMeta.h"
#include "VansStagedFileTransaction.h"

#include <filesystem>
#include <string>

namespace Vans
{
struct VansFileReadSnapshot;
class VansReadFileLease;

class VansAssetMetaStorage
{
public:
    static bool Load(const std::filesystem::path& metaPath, VansAssetMeta& result, std::string& error,
        VansFileReadSnapshot* snapshot = nullptr);
    static bool Load(const VansReadFileLease& file, const std::filesystem::path& metaPath, VansAssetMeta& result,
        std::string& error, VansFileReadSnapshot* snapshot);
    static bool StageSave(
        const std::filesystem::path& metaPath,
        const VansAssetMeta& meta,
        VansStagedFile& stage,
        std::string& error);
    static bool SaveAtomic(const std::filesystem::path& metaPath, const VansAssetMeta& meta, std::string& error);
};
}
