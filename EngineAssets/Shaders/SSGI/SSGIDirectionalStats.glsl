#ifndef SSGI_DIRECTIONAL_STATS_GLSL
#define SSGI_DIRECTIONAL_STATS_GLSL
#ifdef VANS_SHIPPING
layout(set=1,binding=35,std430) readonly buffer SSGIFrame { uint serial; } ssgiFrame;
#define SSGI_FRAME_SERIAL ssgiFrame.serial
#else
#define SSGI_FRAME_SERIAL directionalStatistics.identity.x
// 只在既有 frame fence 退役后读取；CPU 按退休帧槽清零并写入帧身份。
layout(set=1,binding=35,std430) buffer DirectionalStatistics
{
    uvec4 identity; // serial low/high, directions per anchor, explicit E/pi fallback pixels
    uvec4 directions; // trace, reliable screen, world fallback, unknown
    uvec4 anchors; // valid, color rejection, source rejection, surface rejection
    uvec4 reconstruction; // valid pixels, unknown pixels, world-only pixels, sky directions
} directionalStatistics;
#endif
#endif
