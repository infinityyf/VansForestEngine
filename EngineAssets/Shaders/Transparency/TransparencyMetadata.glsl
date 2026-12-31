#ifndef VANS_TRANSPARENCY_METADATA_GLSL
#define VANS_TRANSPARENCY_METADATA_GLSL
#include "TransparencyRecordLayout.h"
layout(std430, set=VANS_TRANSPARENCY_SET, binding=VANS_TRANSPARENCY_BINDING_METADATA) buffer TransparencyMetadata
{
    uint transparencyMetadata[];
};
uint TransparencyTilePage(uvec2 pixel, uint columns)
{
    uvec2 tile = pixel / VANS_TRANSPARENCY_TILE_SIZE;
    return transparencyMetadata[VANS_TRANSPARENCY_METADATA_HEADER_WORDS + tile.y * columns + tile.x];
}
bool TransparencyCompactPage(uint page)
{
    return page >= 0x80000000u && page < VANS_TRANSPARENCY_OVERFLOW_PAGE;
}
// Read only between demand publication and the resident background pass.
bool TransparencyPageNeedsRadiance(uint page, uint suffix)
{
    return transparencyMetadata[suffix] != 0u || transparencyMetadata[suffix + 1u + page] != 0u;
}
#endif
