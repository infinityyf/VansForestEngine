#ifndef VANS_TILE_LIGHT_LAYOUT_H
#define VANS_TILE_LIGHT_LAYOUT_H

#include "../Lights/LightCapacity.h"

// Every uploaded light has one bit. Lists never overflow or fall back to a scene scan.
#define TILE_LIGHT_TILE_SIZE 8
#define TILE_LIGHT_POINT_WORDS ((LIGHT_MAX_POINT_COUNT + 31) / 32)
#define TILE_LIGHT_SPOT_WORDS ((LIGHT_MAX_SPOT_COUNT + 31) / 32)
#ifdef VANS_NO_RECT_LIGHT
#define TILE_LIGHT_RECT_WORDS 0
#else
#define TILE_LIGHT_RECT_WORDS ((LIGHT_MAX_RECT_COUNT + 31) / 32)
#endif
#define TILE_LIGHT_WORDS_PER_TILE (TILE_LIGHT_POINT_WORDS + TILE_LIGHT_SPOT_WORDS + TILE_LIGHT_RECT_WORDS)
#define TILE_LIGHT_HEADER_WORD_COUNT 10

#ifndef __cplusplus
struct TileLightHeader
{
    uint pointOffset;
    uint pointCount;
    uint spotOffset;
    uint spotCount;
    uint rectOffset;
    uint rectCount;
    uint fallbackPoint0;
    uint fallbackPoint1;
    uint fallbackSpot;
    uint fallbackRect;
};
#endif
#endif
