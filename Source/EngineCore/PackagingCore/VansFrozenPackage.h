#pragma once
#include <filesystem>
#include <string>

namespace Vans
{
bool VansSealFrozenPackage(const std::filesystem::path& root, int zstdLevel, std::string& error);
}
