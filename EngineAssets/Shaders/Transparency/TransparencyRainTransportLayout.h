#ifndef VANS_TRANSPARENCY_RAIN_TRANSPORT_LAYOUT_H
#define VANS_TRANSPARENCY_RAIN_TRANSPORT_LAYOUT_H
#define VANS_TRANSPARENCY_RAIN_BINDING_PARAMETERS 49u
#define VANS_TRANSPARENCY_RAIN_PARAMETERS_WORDS 24u
#define VANS_TRANSPARENCY_RAIN_STREAK_KEY_PAIRS 2u
#define VANS_TRANSPARENCY_RAIN_SPLASH_NODE_WORDS 5u
#define VANS_TRANSPARENCY_RAIN_PREFIX_WORDS 4u
#define VANS_TRANSPARENCY_RAIN_KERNEL_SOURCES 65u
#define VANS_TRANSPARENCY_RAIN_INVERSE_NODE_WORDS 3u
#define VANS_TRANSPARENCY_RAIN_SOURCE_STATE_WORDS 4u
#define VANS_TRANSPARENCY_RAIN_SOURCE_CACHE 1u
#define VANS_TRANSPARENCY_RAIN_SOURCE_BACKGROUND 2u
#define VANS_TRANSPARENCY_RAIN_SOURCE_PREFIX 3u
#ifdef __cplusplus
#define VANS_RAIN_UINT std::uint32_t
namespace VansGraphics {
#else
#define VANS_RAIN_UINT uint
#endif
// The following 16 words precede the existing 32-byte DOF parameter snapshot.
struct VansTransparencyRainHeaderGPU
{
    VANS_RAIN_UINT enabled;
    VANS_RAIN_UINT width;
    VANS_RAIN_UINT height;
    VANS_RAIN_UINT streakKeyOffset;
    VANS_RAIN_UINT headOffset;
    VANS_RAIN_UINT nodeOffset;
    VANS_RAIN_UINT nodeCapacity;
    VANS_RAIN_UINT stateOffset;
    VANS_RAIN_UINT prefixOffset;
    VANS_RAIN_UINT prefixStride;
    VANS_RAIN_UINT inverseNodeOffset;
    VANS_RAIN_UINT inverseNodeCapacity;
    VANS_RAIN_UINT firstToken;
    VANS_RAIN_UINT subTexelPrecisionBits;
    VANS_RAIN_UINT kernelSourceStride;
    VANS_RAIN_UINT backgroundPixelCapacity;
};
#ifdef __cplusplus
static_assert(sizeof(VansTransparencyRainHeaderGPU) == 64);
}
#endif
#undef VANS_RAIN_UINT
#endif
