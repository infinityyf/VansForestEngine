#pragma once
#include <filesystem>

namespace Vans
{
// Only engine-owned relative names. Never fall back to the process directory.
std::filesystem::path LocalUserPath(const std::filesystem::path& relative);
}
