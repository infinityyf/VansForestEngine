#pragma once

#include "VansReadFile.h"

#include <atomic>
#include <uv.h>

namespace Vans
{
struct VansReadFileState
{
    ~VansReadFileState();

    uv_file file = -1;
    VansReadFileMetadata metadata;
};

struct VansDirectoryMountState
{
    std::filesystem::path root;
    std::atomic<bool> accepting{true};
};

VansIOError VansMapUVError(int status);
VansIOError VansReadMetadata(const uv_stat_t& stat, VansReadFileMetadata& metadata);
VansIOError VansResolveEntry(const VansDirectoryMountState& mount,
    const std::filesystem::path& entry, std::filesystem::path& path);
VansIOError VansEncodePath(const std::filesystem::path& path, std::string& utf8);
VansIOError VansValidateRead(const VansReadFileLease& file, std::uint64_t offset, std::size_t size);

constexpr std::size_t VansMaxReadChunk = 1024 * 1024;
}
