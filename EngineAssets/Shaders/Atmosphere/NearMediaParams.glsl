#ifndef VANS_NEAR_MEDIA_PARAMS_GLSL
#define VANS_NEAR_MEDIA_PARAMS_GLSL

layout(set = 0, binding = 32) uniform LocalMediaGlobalParams
{
    vec4 depthRangeAndGrid;
    vec4 sliceHistoryAndJitter;
    // x: 最大采样数，y: 最大追踪距离（米）。
    vec4 lightTransmittance;
} uLocalMedia;

#endif
