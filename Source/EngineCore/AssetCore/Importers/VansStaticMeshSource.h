#pragma once

#include "../VansTriangleMeshData.h"
#include "../VansVegetationWindData.h"

#include <filesystem>
#include <string>
#include <vector>

namespace Vans
{
struct VansStaticMeshSource
{
    std::vector<std::uint16_t> packedVertices;
    std::vector<float> positionsAndNormals;
    std::vector<float> texCoords;
    std::vector<int> indices;
    int vertexCount = 0;
    VansVegetationWindData wind;
};

bool ReadStaticMeshSource(const std::filesystem::path& sourcePath,
    bool importTangents, float scaleFactor, VansStaticMeshSource& result, std::string& error);

bool ReadStaticMeshTriangles(const std::filesystem::path& sourcePath,
    bool importTangents, float scaleFactor, VansTriangleMeshData& result, std::string& error);
}

