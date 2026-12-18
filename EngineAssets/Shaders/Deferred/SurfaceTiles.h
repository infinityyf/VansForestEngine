#ifndef VANS_SURFACE_TILES_H
#define VANS_SURFACE_TILES_H
// The shadow receiver workgroup covers 8x8 pixels. Each lighting quad covers 2x2 groups.
#define SURFACE_MASK_SIZE 8u
#define SURFACE_DRAW_SIZE (2u * SURFACE_MASK_SIZE)
#ifdef __cplusplus
namespace VansGraphics
{
    constexpr unsigned SurfaceTileGroups(unsigned size, unsigned step = SURFACE_MASK_SIZE)
    {
        return (size + step - 1) / step;
    }
    constexpr unsigned SurfaceTileCount(unsigned width, unsigned height, unsigned step)
    {
        return SurfaceTileGroups(width, step) * SurfaceTileGroups(height, step);
    }
}
#endif
#endif
