#pragma once

#include <cstdint>

namespace VansGraphics
{
// Skin.comp.hlsl indexes a packed uint16 stream and one base int4/float4 per vertex.
// Optional tail rows are packed by the validated raster binding in the same buffers.
// Empty animation streams can own a placeholder allocation, so byte size alone
// does not establish how many influences have actually been uploaded.
struct VansPathSkinRange
{
    std::uint32_t count, strideWords;

    constexpr std::uint32_t Groups() const { return count / 64u + (count % 64u != 0); }

    constexpr bool Fits(std::uint64_t uploadedVertices, std::uint64_t sourceBytes,
        std::uint64_t idBytes, std::uint64_t weightBytes, std::uint64_t outputBytes,
        std::uint64_t maxRange, std::uint32_t maxGroups) const
    {
        const auto vertexBytes = std::uint64_t(count) * strideWords * 2;
        const auto influenceBytes = std::uint64_t(count) * 16;
        return count && (strideWords == 8 || strideWords == 12) &&
            uploadedVertices >= count && Groups() <= maxGroups &&
            sourceBytes >= vertexBytes && outputBytes >= vertexBytes &&
            idBytes >= influenceBytes && weightBytes >= influenceBytes &&
            sourceBytes <= maxRange && outputBytes <= maxRange &&
            idBytes <= maxRange && weightBytes <= maxRange;
    }
};
static_assert(sizeof(VansPathSkinRange) == 8);
}
