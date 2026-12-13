#ifndef VANS_SSR_RESOLUTION_H
#define VANS_SSR_RESOLUTION_H

// SSR trace textures use one sample per 2x2 block. Temporal history and
// the composed reflection keep the internal render extent.
#ifdef __cplusplus
namespace VansGraphics
{
#define VANS_SSR_UINT unsigned int
#define VANS_SSR_INLINE constexpr
#else
#define VANS_SSR_UINT uint
#define VANS_SSR_INLINE
#endif

const VANS_SSR_UINT SSR_TRACE_GROUP_WIDTH = 8u;
const VANS_SSR_UINT SSR_TRACE_GROUP_HEIGHT = 4u;

VANS_SSR_INLINE VANS_SSR_UINT VansSSRTraceExtent(VANS_SSR_UINT extent)
{
    return extent / 2u + extent % 2u;
}

#ifdef __cplusplus
}
#else
ivec2 VansSSRSourcePixel(ivec2 tracePixel, ivec2 fullSize, uint frame)
{
    ivec2 phase = ivec2(frame & 1u, (frame >> 1u) & 1u);
    return min(tracePixel * 2 + phase, fullSize - 1);
}
#endif

#undef VANS_SSR_UINT
#undef VANS_SSR_INLINE
#endif
