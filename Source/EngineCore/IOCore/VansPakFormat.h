#pragma once
#include <cstdint>
#include <string_view>
#define XXH_INLINE_ALL
#include <common/xxhash.h>

namespace Vans::PakFormat
{
// FPAK v1, little endian. Payload, block table, logical files, fixed trailer.
// A block with stored == raw is uncompressed. Each compressed block is one frame.
constexpr std::string_view Magic = "FRESTPAK";
constexpr std::size_t TrailerSize = Magic.size() + 2 * sizeof(std::uint64_t);
constexpr std::uint32_t BlockSize = 128 * 1024;
constexpr std::uint32_t MaxIndex = 64 * 1024 * 1024;
constexpr std::uint32_t MaxEntries = 256 * 1024;
constexpr std::uint32_t MaxName = 4096;
inline std::uint64_t Hash(std::string_view data)
{
    return XXH64(data.data(), data.size(), 0);
}
}
