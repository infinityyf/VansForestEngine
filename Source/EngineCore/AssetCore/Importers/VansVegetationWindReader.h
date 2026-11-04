#pragma once
#include "../VansVegetationWindData.h"
#include <filesystem>
#include <string>
struct aiMesh;

namespace Vans
{
// Ordinary models return empty data. A present, malformed wind extension fails;
// its data must never silently degrade into static vegetation.
bool ReadVegetationWindGlb(const std::filesystem::path& path,
    VansVegetationWindData& data, std::string& error);
bool ValidateVegetationWindData(const VansVegetationWindData& data, std::string& error);
bool SelectVegetationWindVertices(const VansVegetationWindData& source,
    const std::vector<std::uint32_t>& recordIndices, VansVegetationWindData& mesh,
    std::string& error);
bool RemapVegetationWindMesh(const VansVegetationWindData& source,
    const aiMesh& imported, VansVegetationWindData& mesh, std::string& error);
}
