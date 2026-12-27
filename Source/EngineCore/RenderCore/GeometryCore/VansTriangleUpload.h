#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace VansGraphics
{
// Raw imports and cache hits use the same packed vertices and signed source indices.
// A failed narrowing attempt must never turn a bad triangle into a 32-bit upload.
inline const char* PrepareTriangleUpload(int vertexCount, std::uint32_t stride,
    std::size_t packedWords, int indexCount, const std::vector<int>& indices,
    bool allowCompact, std::vector<std::uint16_t>& compact)
{
    compact.clear();
    if (vertexCount <= 0 || !stride || stride % sizeof(std::uint16_t) ||
        std::uint64_t(vertexCount) * (stride / sizeof(std::uint16_t)) != packedWords)
        return "inconsistent packed vertex count or stride";
    if (indexCount <= 0 || indexCount % 3 || std::size_t(indexCount) != indices.size())
        return "inconsistent triangle index count";

    const bool narrow = allowCompact && vertexCount <= 65536;
    if (narrow) compact.reserve(indices.size());
    for (const int index : indices)
    {
        if (index < 0 || index >= vertexCount)
        {
            compact.clear();
            return "triangle index outside vertex range";
        }
        if (narrow) compact.push_back(static_cast<std::uint16_t>(index));
    }
    return nullptr;
}

// Deformed streams may use different buffers from the uploaded mesh. Account
// for the full stride because the same storage is also read by PT hit shading.
constexpr bool TriangleBuffersFit(std::uint32_t vertices, std::uint32_t stride, std::uint64_t vertexBytes,
    std::uint32_t indices, std::uint32_t elementBytes, std::uint64_t indexBytes)
{
    return vertices && stride && std::uint64_t(vertices) * stride <= vertexBytes &&
        indices && indices % 3 == 0 && (elementBytes == 2 || elementBytes == 4) &&
        std::uint64_t(indices) * elementBytes <= indexBytes;
}
}
