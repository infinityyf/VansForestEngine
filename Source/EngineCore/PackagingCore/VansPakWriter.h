#pragma once
#include <filesystem>
#include <map>
#include <cstdint>
#include <string>

namespace Vans
{
class VansDirectoryMount;
struct VansFrozenFile
{
    std::filesystem::path path;
    std::uint64_t size;
    std::uint64_t hash;
};
using VansPakInputs = std::map<std::string, VansFrozenFile>;
bool VansWritePak(const std::filesystem::path& path, const VansPakInputs& inputs, int zstdLevel,
    VansDirectoryMount& check, std::string& error);
}
