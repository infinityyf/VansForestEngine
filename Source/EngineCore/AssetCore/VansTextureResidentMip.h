#pragma once

#include <algorithm>
#include <cstdint>

namespace Vans
{
inline std::uint32_t SelectTextureResidentMip(
    std::uint32_t width, std::uint32_t height, std::uint32_t maxResidentDimension)
{
    std::uint32_t mip = 0;
    if (maxResidentDimension == 0)
        return mip;
    while (width > maxResidentDimension || height > maxResidentDimension)
    {
        width = std::max(1u, width / 2u);
        height = std::max(1u, height / 2u);
        ++mip;
    }
    return mip;
}
}
