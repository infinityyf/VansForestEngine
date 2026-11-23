#include "VansTriangleMeshData.h"

#include <limits>

namespace Vans
{
bool AppendRawMeshTriangles(int count, const std::vector<float>& rawPositions,
    const std::vector<int>& rawIndices, const std::string& source,
    VansTriangleMeshData& output, std::string& error)
{
    if (count <= 0)
    {
        error = "Mesh has no CPU vertices: " + source;
        return false;
    }
    const auto vertexCount = static_cast<std::size_t>(count);
    const std::size_t rawStride = rawPositions.size() / vertexCount;
    const std::size_t stride = rawStride >= 8 ? 8 : rawStride >= 4 ? 4 : rawStride >= 3 ? 3 : 0;
    const auto vertexOffset = output.VertexCount();
    if (!stride || rawIndices.size() < 3 || rawIndices.size() % 3 ||
        vertexOffset > (std::numeric_limits<std::uint32_t>::max)() ||
        vertexCount > (std::numeric_limits<std::uint32_t>::max)() - vertexOffset)
    {
        error = "Mesh has no valid CPU triangle data or exceeded index capacity: " + source;
        return false;
    }

    const auto originalIndices = output.indices.size();
    output.positions.reserve(output.positions.size() + vertexCount * 3);
    output.indices.reserve(originalIndices + rawIndices.size());
    for (const auto index : rawIndices)
    {
        if (index < 0 || static_cast<std::size_t>(index) >= vertexCount)
        {
            output.indices.resize(originalIndices);
            error = "Mesh contains an out-of-range CPU triangle index: " + source;
            return false;
        }
        output.indices.push_back(static_cast<std::uint32_t>(vertexOffset + index));
    }

    for (std::size_t vertex = 0; vertex < vertexCount; ++vertex)
    {
        const auto xyz = rawPositions.data() + vertex * stride;
        output.positions.push_back(xyz[0]);
        output.positions.push_back(xyz[1]);
        output.positions.push_back(xyz[2]);
    }
    error.clear();
    return true;
}
}
