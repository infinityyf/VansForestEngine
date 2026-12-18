#pragma once
#include <filesystem>
#include <string>

namespace Vans
{
bool VansPackagePathWithin(const std::filesystem::path& child, const std::filesystem::path& parent);
bool VansSealFrozenPackage(const std::filesystem::path& root, int zstdLevel, std::string& error);
}
