#include "VansJsonFileStorage.h"

#include "VansFileStorage.h"
#include "../Serialization/VansJsonDocumentCodec.h"

#include <nlohmann/json.hpp>

#include <utility>

namespace Vans
{
using Json = nlohmann::json;
using Ordered = nlohmann::ordered_json;
using Path = std::filesystem::path;

template<typename JsonT>
bool VansJsonFileStorage::Read(const Path& path, JsonT& root, std::string& error,
    VansFileReadSnapshot* snapshot, std::uint64_t limit, const VansReadFileLease* file)
{
    root = JsonT();
    std::string bytes;
    const bool read = file
        ? VansFileStorage::ReadAllBytes(*file, path, bytes, error, limit, snapshot)
        : VansFileStorage::ReadAllBytes(path, bytes, error, limit, snapshot);
    return read && VansJsonDocumentCodec::Parse(bytes, root, error);
}

template<typename JsonT>
bool VansJsonFileStorage::StageWrite(const Path& path, const JsonT& root, VansStagedFile& stage,
    std::string& error, const VansFileReadSnapshot* expected)
{
    stage = {};
    if (expected && expected->state == VansFileReadSnapshot::State::Unavailable)
    {
        error = "Cannot replace unreadable document";
        return false;
    }
    std::string bytes;
    JsonT verification;
    if (!VansJsonDocumentCodec::Emit(root, bytes, error) ||
        !VansJsonDocumentCodec::Parse(bytes, verification, error))
        return false;
    if (verification != root)
    {
        error = "Emitted JSON verification failed";
        return false;
    }
    if (!VansFileStorage::StageWriteBytes(path, bytes, stage, error))
        return false;
    if (expected)
    {
        stage.requireAbsent = expected->state == VansFileReadSnapshot::State::Missing;
        if (!stage.requireAbsent)
            stage.expectedTarget = expected->fingerprint;
    }
    return true;
}

bool VansJsonFileStorage::PendingBackup(const Path& path, Path& backup, std::string& error)
{
    backup.clear();
    const auto prefix = (path.filename() += ".bak.").native();
    std::error_code ec;
    for (std::filesystem::directory_iterator it(path.parent_path(), ec), end; !ec && it != end; it.increment(ec))
    {
        if (it->path().filename().native().find(prefix) != 0) continue;
        error = "Backup awaiting recovery";
        if (!backup.empty() || it->is_symlink(ec) || !it->is_regular_file(ec)) return false;
        backup = it->path();
    }
    if (!ec || ec == std::errc::no_such_file_or_directory) return true;
    error = ec.message();
    return false;
}

template<typename JsonT>
bool VansJsonFileStorage::WriteAtomic(const Path& path, const JsonT& root, std::string& error,
    const VansFileReadSnapshot* expected)
{
    Path backup;
    if (expected && expected->state == VansFileReadSnapshot::State::Missing &&
        (!PendingBackup(path, backup, error) || !backup.empty()))
        return false;
    VansStagedFile stage;
    if (!StageWrite(path, root, stage, error, expected))
        return false;
    VansStagedFileTransaction transaction;
    transaction.Add(std::move(stage));
    return transaction.Publish(error);
}

template bool VansJsonFileStorage::Read(const Path&, Json&, std::string&, VansFileReadSnapshot*, std::uint64_t, const VansReadFileLease*);
template bool VansJsonFileStorage::Read(const Path&, Ordered&, std::string&, VansFileReadSnapshot*, std::uint64_t, const VansReadFileLease*);
template bool VansJsonFileStorage::StageWrite(const Path&, const Json&, VansStagedFile&, std::string&, const VansFileReadSnapshot*);
template bool VansJsonFileStorage::StageWrite(const Path&, const Ordered&, VansStagedFile&, std::string&, const VansFileReadSnapshot*);
template bool VansJsonFileStorage::WriteAtomic(const Path&, const Json&, std::string&, const VansFileReadSnapshot*);
template bool VansJsonFileStorage::WriteAtomic(const Path&, const Ordered&, std::string&, const VansFileReadSnapshot*);
}
