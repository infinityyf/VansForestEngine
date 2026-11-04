#pragma once
#include <array>
#include <cstdint>
#include <string_view>

namespace Vans
{
// One definition for live rendering and authoring material capture.
inline std::array<std::uint8_t,4> DefaultMaterialTexturePixel(std::string_view name)
{
    if(name=="defaultMetal")return {0,0,0,255};
    if(name=="defaultNormal")return {128,128,255,255};
    return {255,255,255,255};
}
}
