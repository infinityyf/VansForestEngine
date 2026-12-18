#pragma once

#include "VansStagedFileTransaction.h"

#include <filesystem>
#include <nlohmann/json_fwd.hpp>
#include <string>

namespace Vans
{
class VansReadFileLease;
struct VansFileReadSnapshot;

class VansJsonFileStorage
{
public:
    using OrderedJson = nlohmann::ordered_json;
    using BasicJson = nlohmann::json;
    static bool PendingBackup(const std::filesystem::path& path, std::filesystem::path& backup, std::string& error);

    template<typename JsonT>
    static bool Read(const std::filesystem::path& path, JsonT& root, std::string& error,
        VansFileReadSnapshot* snapshot = nullptr, std::uint64_t limit = UINT64_MAX, const VansReadFileLease* file = nullptr);
    template<typename JsonT>
    static bool Read(const VansReadFileLease& file, const std::filesystem::path& path,
        JsonT& root, std::string& error, VansFileReadSnapshot* snapshot)
    {
        return Read(path, root, error, snapshot, UINT64_MAX, &file);
    }
    template<typename JsonT>
    static bool StageWrite(const std::filesystem::path& path, const JsonT& root, VansStagedFile& stage,
        std::string& error, const VansFileReadSnapshot* expected = nullptr);
    template<typename JsonT>
    static bool WriteAtomic(const std::filesystem::path& path, const JsonT& root, std::string& error,
        const VansFileReadSnapshot* expected = nullptr);
};
}
