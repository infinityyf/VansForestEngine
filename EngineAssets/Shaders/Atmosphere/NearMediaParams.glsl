#ifndef VANS_NEAR_MEDIA_PARAMS_GLSL
#define VANS_NEAR_MEDIA_PARAMS_GLSL

layout(set = 1, binding = 2) uniform LocalMediaParams
{
    vec4 depthRangeAndGrid;
    vec4 sliceHistoryAndVolumeCount;
    vec4 localFogTileGridAndLimits;
    // x: 最大采样数，y: 最大追踪距离（米）。
    vec4 lightTransmittance;
} uLocal;

#endif
