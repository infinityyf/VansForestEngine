#ifndef VANS_SSR_RESOLUTION_H
#define VANS_SSR_RESOLUTION_H

// SSR intermediate grid only; main depth, motion, temporal histories and output stay full-size.
#define VANS_SSR_DOWNSAMPLE_FACTOR 2u
#ifdef __cplusplus
namespace VansGraphics {
// CPU/GLSL 共用无外部 include 的 32 位网格计算。
static_assert(sizeof(unsigned int) == 4, "SSR coordinates require 32-bit unsigned int");
#define VANS_SSR_UINT unsigned int
#define VANS_SSR_INLINE constexpr
#else
#define VANS_SSR_UINT uint
#define VANS_SSR_INLINE
#endif
VANS_SSR_INLINE VANS_SSR_UINT VansSSRTraceExtent(VANS_SSR_UINT full)
{
    return full / VANS_SSR_DOWNSAMPLE_FACTOR + (full % VANS_SSR_DOWNSAMPLE_FACTOR != 0u ? 1u : 0u);
}
VANS_SSR_INLINE VANS_SSR_UINT VansSSRSourceCoordinate(VANS_SSR_UINT sampleIndex,
    VANS_SSR_UINT full, VANS_SSR_UINT phase)
{
    if (full == 0u) return 0u;
    VANS_SSR_UINT source = sampleIndex * VANS_SSR_DOWNSAMPLE_FACTOR + phase % VANS_SSR_DOWNSAMPLE_FACTOR;
    return source < full ? source : full - 1u;
}
#ifdef __cplusplus
}
#else
ivec2 VansSSRSourcePixel(ivec2 samplePixel, ivec2 fullSize, uint frame)
{
    return ivec2(VansSSRSourceCoordinate(uint(samplePixel.x), uint(fullSize.x), frame & 1u),
                 VansSSRSourceCoordinate(uint(samplePixel.y), uint(fullSize.y), (frame >> 1u) & 1u));
}
#endif
#undef VANS_SSR_UINT
#undef VANS_SSR_INLINE
#endif
